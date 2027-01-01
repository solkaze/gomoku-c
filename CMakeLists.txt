cmake_minimum_required(VERSION 3.14)

project(Gomoku_ai C)

message("project name is automaically set as: ${PROJECT_NAME}")

set(PROJECT_VERSION 1.0.0)
set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED True)
set(CMAKE_C_EXTENSIONS OFF)

set(SRC
  src/.libgomoku.c
  src/alpha_beta.c
  src/bit_board.c
  src/csv_data.c
  src/evaluate.c
  src/four_win.c
  src/gomoku_ai.c
  src/gomoku.c
  src/prohibit.c
  src/threat_win.c
  src/zobrist_hash.c
)

set(HEADERS
  include/alpha_beta.h
  include/bit_board.h
  include/csv_data.h
  include/evaluate.h
  include/four_win.h
  include/gomoku_ai.h
  include/gomoku.h
  include/prohibit.h
  include/threat_win.h
  include/uint256.h
  include/zobrist_hash.h
)

add_executable(gomoku ${SRC} ${HEADERS})
target_include_directories(gomoku PUBLIC include)

target_compile_options(gomoku PRIVATE -Wall -Wextra -g3 -O3)

# ビルドするマシンのSIMD命令(AVX2など)を使う。別のマシンに配布する場合は -DGOMOKU_NATIVE=OFF
option(GOMOKU_NATIVE "Optimize for the build machine" ON)
if(GOMOKU_NATIVE)
  target_compile_options(gomoku PRIVATE -march=native)
endif()

# インクルードディレクトリを指定
target_include_directories(gomoku PRIVATE ${Curses_INCLUDE_DIRS} include)

# 並列探索に使うスレッド
set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)
target_link_libraries(gomoku PRIVATE Threads::Threads)

# データフォルダのパス
set(DATA_DIR ${CMAKE_SOURCE_DIR}/data)

add_custom_command(
    TARGET gomoku POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
    ${CMAKE_SOURCE_DIR}/data $<TARGET_FILE_DIR:gomoku>/data
)

# テスト (ctest で実行)
enable_testing()
set(TEST_SRC ${SRC})
list(REMOVE_ITEM TEST_SRC src/gomoku.c)
add_executable(test_ai test/test_ai.c ${TEST_SRC})
target_include_directories(test_ai PRIVATE include)
target_link_libraries(test_ai PRIVATE Threads::Threads)
target_compile_options(test_ai PRIVATE -Wall -Wextra -O3)
if(GOMOKU_NATIVE)
  target_compile_options(test_ai PRIVATE -march=native)
endif()
add_test(NAME test_ai COMMAND test_ai WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
