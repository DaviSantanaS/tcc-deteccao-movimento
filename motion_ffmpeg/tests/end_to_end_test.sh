#!/usr/bin/env bash
# Teste ponta a ponta do motion_ffmpeg.
#
# Uso: end_to_end_test.sh <executavel> [file|rtsp] [device=cpu]
#   file: le o video sintetico direto do arquivo.
#   rtsp: publica o video no MediaMTX (MEDIAMTX_BIN) e le por RTSP.
#
# Video sintetico: fundo cinza parado por 16 s; um quadrado branco se move de
# 6 s a 9 s. GOP de 1 s (keyframe a cada 30 frames) e B-frames.
# Com pre=2 s e pos=2 s, o evento esperado vai de ~4 s (keyframe <= 6-2) ate
# ~11.1 s (fim do movimento + 3 frames de histerese + 2 s).
set -euo pipefail

MOTION_BIN="$1"
MODE="${2:-file}"
DEVICE="${3:-cpu}"
WORK_DIR="$(mktemp -d "${TMPDIR:-/tmp}/motion_ffmpeg_e2e.XXXXXX")"
MEDIAMTX_PID=""
PUBLISHER_PID=""

cleanup() {
  [[ -n "${PUBLISHER_PID}" ]] && kill "${PUBLISHER_PID}" 2>/dev/null || true
  [[ -n "${MEDIAMTX_PID}" ]] && kill "${MEDIAMTX_PID}" 2>/dev/null || true
  wait 2>/dev/null || true
  if [[ "${KEEP_WORK_DIR:-0}" == "1" ]]; then
    echo "Arquivos mantidos em ${WORK_DIR}"
  else
    rm -rf "${WORK_DIR}"
  fi
}
trap cleanup EXIT

fail() { echo "[FAIL] $*"; exit 1; }

INPUT_VIDEO="${WORK_DIR}/input.mp4"
ffmpeg -v error -y \
  -f lavfi -i "color=c=gray:s=320x240:r=30:d=16" \
  -f lavfi -i "color=c=white:s=60x60:r=30:d=16" \
  -filter_complex "[0][1]overlay=x='40+60*(t-6)':y=90:enable='between(t,6,9)'" \
  -c:v libx264 -preset veryfast -g 30 -keyint_min 30 -sc_threshold 0 -bf 2 -pix_fmt yuv420p \
  "${INPUT_VIDEO}"

OUTPUT_DIR="${WORK_DIR}/recordings"
LOG_FILE="${WORK_DIR}/motion_ffmpeg.log"

if [[ "${MODE}" == "file" ]]; then
  INPUT_SOURCE="${INPUT_VIDEO}"
  "${MOTION_BIN}" "${INPUT_SOURCE}" "${OUTPUT_DIR}" 2 2 1.0 2 3 "${DEVICE}" > "${LOG_FILE}" 2>&1 \
    || { cat "${LOG_FILE}"; fail "motion_ffmpeg terminou com erro"; }
elif [[ "${MODE}" == "rtsp" ]]; then
  [[ -x "${MEDIAMTX_BIN:-}" ]] || fail "defina MEDIAMTX_BIN com o executavel do MediaMTX"
  RTSP_PORT="${RTSP_PORT:-18554}"
  cat > "${WORK_DIR}/mediamtx.yml" <<EOF
logLevel: warn
rtspAddress: :${RTSP_PORT}
rtspTransports: [tcp]
rtmp: false
hls: false
webrtc: false
srt: false
paths:
  all_others:
EOF
  "${MEDIAMTX_BIN}" "${WORK_DIR}/mediamtx.yml" > "${WORK_DIR}/mediamtx.log" 2>&1 &
  MEDIAMTX_PID=$!
  sleep 1
  INPUT_SOURCE="rtsp://127.0.0.1:${RTSP_PORT}/test"
  # 1 s de folga antes do video para o leitor conectar; -re publica em tempo real.
  ffmpeg -v error -re -i "${INPUT_VIDEO}" -c copy -f rtsp -rtsp_transport tcp "${INPUT_SOURCE}" &
  PUBLISHER_PID=$!
  sleep 0.5
  # O leitor entra no meio do primeiro GOP: o detector perde os primeiros
  # frames, mas o evento ainda comeca depois do aquecimento de 1 s.
  "${MOTION_BIN}" "${INPUT_SOURCE}" "${OUTPUT_DIR}" 2 2 1.0 2 3 "${DEVICE}" > "${LOG_FILE}" 2>&1 \
    || { cat "${LOG_FILE}"; fail "motion_ffmpeg terminou com erro"; }
  wait "${PUBLISHER_PID}" || true
  PUBLISHER_PID=""
else
  fail "modo invalido: ${MODE}"
fi

cat "${LOG_FILE}"

mapfile -t OUTPUT_FILES < <(find "${OUTPUT_DIR}" -name '*.mp4' | sort)
[[ ${#OUTPUT_FILES[@]} -eq 1 ]] || fail "esperado 1 MP4, encontrados ${#OUTPUT_FILES[@]}"
OUTPUT_VIDEO="${OUTPUT_FILES[0]}"

# 1. O arquivo decodifica sem erros.
DECODE_ERRORS="$(ffmpeg -v error -i "${OUTPUT_VIDEO}" -f null - 2>&1 || true)"
[[ -z "${DECODE_ERRORS}" ]] || fail "erros ao decodificar o MP4: ${DECODE_ERRORS}"

# 2. Codec preservado e duracao dentro da janela esperada.
CODEC="$(ffprobe -v error -select_streams v:0 -show_entries stream=codec_name -of csv=p=0 "${OUTPUT_VIDEO}")"
[[ "${CODEC}" == "h264" ]] || fail "codec inesperado: ${CODEC}"
DURATION="$(ffprobe -v error -show_entries format=duration -of csv=p=0 "${OUTPUT_VIDEO}")"
awk -v d="${DURATION}" 'BEGIN { exit !(d >= 6.5 && d <= 8.2) }' \
  || fail "duracao ${DURATION}s fora de [6.5, 8.2]"

# 3. O primeiro pacote e keyframe.
# sed -n 1p le a entrada inteira; head -1 fecharia o pipe e, com pipefail,
# o SIGPIPE do ffprobe abortaria o script.
FIRST_FLAGS="$(ffprobe -v error -select_streams v:0 -show_entries packet=flags -of csv=p=0 "${OUTPUT_VIDEO}" | sed -n 1p)"
[[ "${FIRST_FLAGS}" == K* ]] || fail "primeiro pacote nao e keyframe (flags=${FIRST_FLAGS})"

# 4. Sem transcoding: os bytes de cada pacote gravado aparecem, na mesma
#    ordem e sem lacunas, na sequencia de pacotes da entrada.
#    No modo RTSP o depacketizador troca AVCC por Annex B, entao a comparacao
#    byte a byte so vale no modo file.
if [[ "${MODE}" == "file" ]]; then
  hash_packets() {
    ffprobe -v error -select_streams v:0 -show_data_hash md5 -show_entries packet=data_hash -of csv=p=0 "$1"
  }
  hash_packets "${INPUT_VIDEO}" > "${WORK_DIR}/input_hashes.txt"
  hash_packets "${OUTPUT_VIDEO}" > "${WORK_DIR}/output_hashes.txt"
  OUTPUT_PACKET_COUNT="$(wc -l < "${WORK_DIR}/output_hashes.txt")"
  FIRST_OUTPUT_HASH="$(sed -n 1p "${WORK_DIR}/output_hashes.txt")"
  START_LINE="$(grep -n -F "${FIRST_OUTPUT_HASH}" "${WORK_DIR}/input_hashes.txt" | sed -n 1p | cut -d: -f1)"
  [[ -n "${START_LINE}" ]] || fail "primeiro pacote gravado nao existe na entrada"
  END_LINE=$((START_LINE + OUTPUT_PACKET_COUNT - 1))
  sed -n "${START_LINE},${END_LINE}p" "${WORK_DIR}/input_hashes.txt" \
    | cmp -s - "${WORK_DIR}/output_hashes.txt" \
    || fail "pacotes gravados diferem de uma sequencia contigua da entrada"
  # O pacote inicial (linha START_LINE, base 1) e o frame START_LINE-1; a 30 fps:
  START_SECONDS="$(awk -v l="${START_LINE}" 'BEGIN { printf "%.3f", (l - 1) / 30 }')"
  awk -v s="${START_SECONDS}" 'BEGIN { exit !(s >= 3.9 && s <= 4.1) }' \
    || fail "evento comeca em ${START_SECONDS}s; esperado o keyframe de 4s"
  echo "PACKETS output=${OUTPUT_PACKET_COUNT} start_in_input=${START_SECONDS}s (bytes identicos)"
fi

echo "[PASS] end_to_end ${MODE} device=${DEVICE} duration=${DURATION}s file=$(basename "${OUTPUT_VIDEO}")"
