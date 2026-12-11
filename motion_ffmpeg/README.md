# motion_ffmpeg

Versão enxuta do `motion_mog2`: recebe RTSP, decodifica, detecta movimento com
MOG2 e grava cada evento em MP4 por remux, sem transcoding. O MP4 inclui o
pré-evento e o pós-evento, ambos configuráveis em segundos.

## Diferença para o `motion_mog2`

O `motion_mog2` decodifica com `cv::cudacodec::VideoReader`. Esse reader lê os
pacotes em uma thread própria e decodifica com antecedência. Por isso o
`motion_mog2` precisa de uma fonte raw própria, de um filtro Annex B, de uma
fila com mutex e "fronteira" e de uma margem de lookback estimada.

Aqui, o FFmpeg faz o demux **e** a decodificação na mesma thread:

```text
1. StreamReceiver::readPacket()            → pacote codificado
3. FrameDecoder::decodePacket()            → frame (GPU com CUDA, ou CPU)
   └─ MotionDetector::detectMotion()       → movimento ativo?
      └─ 4. EventRecorder::onFrame(pts)    → abre/fecha o MP4 do evento
2. EventRecorder::onPacket(pacote)         → buffer de pré-evento, ou direto no MP4
```

- O pré-evento e o pós-evento são medidos pelo **pts** dos frames, não por contagem de pacotes.
- O buffer só corta em keyframes. Sem evento, ele guarda o pré-evento mais, no máximo, 1 GOP.
- Se o movimento voltar durante o pós-evento, a gravação continua no mesmo arquivo.

O código está organizado por passo do fluxo (`include/` e `src/` têm as mesmas pastas):

| Pasta | Passo | Classes |
|---|---|---|
| `1_receive/` | receber a stream RTSP | `StreamReceiver`: demux com libavformat (RTSP por TCP, timeout) |
| `2_buffer/` | guardar num buffer | `PacketRingBuffer`: pré-evento cortado em keyframes |
| `3_detect/` | detectar movimento | `FrameDecoder` (decode, CUDA opcional, fallback CPU) e `MotionDetector` (MOG2 + histerese) |
| `4_record/` | salvar o conteúdo do buffer | `EventRecorder` (ocioso / esperando keyframe / gravando / pós-evento) e `Mp4FileSink` (remux) |
| `common/` | — | `FfmpegPtr.hpp`: ponteiros RAII do FFmpeg |

A decodificação fica em `3_detect/` porque o frame decodificado só serve ao
MOG2; o MP4 é feito com os pacotes originais.

## Uso

```bash
cmake -S motion_ffmpeg -B motion_ffmpeg/build -DOpenCV_DIR=<opencv com CUDA>/lib/cmake/opencv4
cmake --build motion_ffmpeg/build -j
motion_ffmpeg/build/motion_ffmpeg rtsp://127.0.0.1:8554/video ./recordings 5 5 1.0 2 3 auto
#                                  entrada                    saida  pre pos limiar inicio fim device
```

`device`:
- `auto` usa CUDA se o FFmpeg conseguir criar o device e cai para CPU se não conseguir;
- `cuda` exige GPU;
- `cpu` força software.

O caminho GPU do MOG2 só é compilado quando o OpenCV tem `cudabgsegm`,
`cudafilters` e `cudaarithm`.

## Testes

```bash
cd motion_ffmpeg/build && ctest --output-on-failure
```

- `packet_ring_buffer_tests`, `event_recorder_tests` e `motion_hysteresis_tests` são unitários.
- `end_to_end_file_test` gera um vídeo H.264 sintético, com um quadrado se movendo de 6 s a 9 s, roda o executável e confere: 1 MP4, decodificação sem erros, duração entre 6.5 e 8.2 s, primeiro pacote keyframe e bytes dos pacotes idênticos a um trecho contínuo da entrada.

Teste por RTSP (precisa do MediaMTX) e teste com GPU:

```bash
MEDIAMTX_BIN=/caminho/mediamtx motion_ffmpeg/tests/end_to_end_test.sh motion_ffmpeg/build/motion_ffmpeg rtsp cpu
MEDIAMTX_BIN=/caminho/mediamtx motion_ffmpeg/tests/end_to_end_test.sh motion_ffmpeg/build/motion_ffmpeg rtsp cuda
motion_ffmpeg/tests/end_to_end_test.sh motion_ffmpeg/build/motion_ffmpeg file cuda
```

## Não verificado

- O caminho CUDA (NVDEC via libavcodec + `cv::cuda` MOG2) compila só onde o OpenCV tem CUDA e não foi executado na máquina de desenvolvimento, que não tem GPU NVIDIA.
- A sincronização entre a cópia do NVDEC para o frame (feita pelo FFmpeg) e o stream do OpenCV não foi conferida no código-fonte do FFmpeg. A hipótese é que o stream padrão legado da CUDA serializa as duas operações.
