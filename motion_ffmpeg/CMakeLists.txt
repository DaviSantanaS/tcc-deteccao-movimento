cmake_minimum_required(VERSION 3.14)
project(motion_ffmpeg LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Os modulos CUDA (cudabgsegm, cudafilters, cudaarithm) sao opcionais: se o
# OpenCV os tiver, o MotionDetector compila o caminho GPU automaticamente.
find_package(OpenCV 4.5 REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(LIBAVCODEC REQUIRED IMPORTED_TARGET libavcodec)
pkg_check_modules(LIBAVFORMAT REQUIRED IMPORTED_TARGET libavformat)
pkg_check_modules(LIBAVUTIL REQUIRED IMPORTED_TARGET libavutil)

add_library(motion_ffmpeg_core STATIC
        src/1_receive/StreamReceiver.cpp
        src/2_buffer/PacketRingBuffer.cpp
        src/3_detect/FrameDecoder.cpp
        src/3_detect/MotionDetector.cpp
        src/4_record/EventRecorder.cpp
        src/4_record/Mp4FileSink.cpp
)
target_include_directories(motion_ffmpeg_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_options(motion_ffmpeg_core PRIVATE -Wall -Wextra)
target_link_libraries(motion_ffmpeg_core PUBLIC
        ${OpenCV_LIBS}
        PkgConfig::LIBAVCODEC
        PkgConfig::LIBAVFORMAT
        PkgConfig::LIBAVUTIL
)

add_executable(motion_ffmpeg src/main.cpp)
target_compile_options(motion_ffmpeg PRIVATE -Wall -Wextra)
target_link_libraries(motion_ffmpeg PRIVATE motion_ffmpeg_core)

include(CTest)
if(BUILD_TESTING)
    foreach(test_name packet_ring_buffer_tests event_recorder_tests motion_hysteresis_tests)
        add_executable(${test_name} tests/${test_name}.cpp)
        target_link_libraries(${test_name} PRIVATE motion_ffmpeg_core)
        add_test(NAME ${test_name} COMMAND ${test_name})
    endforeach()

    # Teste ponta a ponta: gera um video H.264 sintetico com movimento
    # conhecido, roda o executavel e confere o MP4 com ffprobe.
    add_test(NAME end_to_end_file_test
             COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/end_to_end_test.sh $<TARGET_FILE:motion_ffmpeg> file)
endif()
