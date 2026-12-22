# Builds the AI-on-the-edge-device firmware as a Linux program.
#   SRC: patched copy of upstream/, created by build.sh
cmake_minimum_required(VERSION 3.16)
project(aiote C CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_EXTENSIONS ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()
find_package(Threads REQUIRED)
find_package(CURL REQUIRED)
find_package(JPEG REQUIRED)

# ---------- TensorFlow Lite Micro, same version as the original with the portable kernels ----------
set(TF ${TFLM}/tensorflow/lite)
set(kernels add add_common conv conv_common dequantize dequantize_common fully_connected fully_connected_common kernel_util
    leaky_relu leaky_relu_common mul mul_common pooling pooling_common quantize quantize_common reshape reshape_common
    softmax softmax_common)
list(TRANSFORM kernels PREPEND ${TF}/micro/kernels/)
list(TRANSFORM kernels APPEND .cc)
set(micro flatbuffer_utils memory_helpers micro_allocation_info micro_allocator micro_context micro_interpreter_context
    micro_interpreter_graph micro_interpreter micro_log micro_op_resolver micro_profiler micro_resource_variable micro_utils
    debug_log system_setup micro_time
    tflite_bridge/flatbuffer_conversions_bridge tflite_bridge/micro_error_reporter
    memory_planner/greedy_memory_planner memory_planner/linear_memory_planner
    arena_allocator/non_persistent_arena_buffer_allocator arena_allocator/persistent_arena_buffer_allocator
    arena_allocator/single_arena_buffer_allocator)
list(TRANSFORM micro PREPEND ${TF}/micro/)
list(TRANSFORM micro APPEND .cc)
add_library(tflm STATIC ${kernels} ${micro}
    ${TF}/kernels/kernel_util.cc ${TF}/core/c/common.cc ${TF}/core/api/flatbuffer_conversions.cc ${TF}/core/api/tensor_utils.cc
    ${TF}/kernels/internal/common.cc ${TF}/kernels/internal/quantization_util.cc ${TF}/kernels/internal/portable_tensor_utils.cc
    ${TF}/kernels/internal/tensor_utils.cc ${TF}/kernels/internal/tensor_ctypes.cc
    ${TF}/kernels/internal/reference/portable_tensor_utils.cc ${TF}/kernels/internal/reference/comparisons.cc
    ${TFLM}/tensorflow/compiler/mlir/lite/core/api/error_reporter.cc ${TFLM}/tensorflow/compiler/mlir/lite/schema/schema_utils.cc)
target_include_directories(tflm SYSTEM PUBLIC ${TFLM} ${TFLM}/third_party/gemmlowp ${TFLM}/third_party/flatbuffers/include ${TFLM}/third_party/ruy)
target_compile_definitions(tflm PUBLIC TF_LITE_STATIC_MEMORY TF_LITE_DISABLE_X86_NEON)
target_compile_options(tflm PRIVATE -O3 -w -fno-rtti -fno-exceptions)

# ---------- firmware ----------
set(COMP ${SRC}/code/components)
file(GLOB fw_sources ${COMP}/jomjol_*/*.cpp ${COMP}/jomjol_fileserver_ota/miniz/*.c ${COMP}/openmetrics/*.cpp ${SRC}/code/main/*.cpp)
file(GLOB fw_includes LIST_DIRECTORIES true ${COMP}/jomjol_* ${COMP}/openmetrics)
file(GLOB port_sources ${CMAKE_SOURCE_DIR}/port/src/*.cpp ${CMAKE_SOURCE_DIR}/port/src/*.c)
add_executable(aiote ${fw_sources} ${port_sources} ${CMAKE_BINARY_DIR}/version.cpp)
target_include_directories(aiote PRIVATE ${CMAKE_SOURCE_DIR}/port/include ${fw_includes} ${COMP}/jomjol_fileserver_ota/miniz
    ${COMP}/stb ${SRC}/code/include ${SRC}/code/main /usr/include/cjson)
target_compile_definitions(aiote PRIVATE BOARD_ESP32CAM_AITHINKER ENABLE_MQTT ENABLE_INFLUXDB ENABLE_WEBHOOK MQTT_ENABLE_SSL)
set_source_files_properties(${fw_sources} PROPERTIES COMPILE_OPTIONS "-w;-funsigned-char;-include;esp_port.h")
set_source_files_properties(${port_sources} PROPERTIES COMPILE_OPTIONS "-Wall")
target_link_libraries(aiote PRIVATE tflm Threads::Threads CURL::libcurl JPEG::JPEG mosquitto cjson)

string(TIMESTAMP BUILD_TIME "%Y-%m-%d %H:%M")
file(WRITE ${CMAKE_BINARY_DIR}/version.cpp "extern \"C\" {
extern const char *GIT_TAG, *GIT_REV, *GIT_BRANCH, *BUILD_TIME;
const char *GIT_TAG = \"${VERSION}\";
const char *GIT_REV = \"${REVISION}\";
const char *GIT_BRANCH = \"\";
const char *BUILD_TIME = \"${BUILD_TIME}\";
}
")
