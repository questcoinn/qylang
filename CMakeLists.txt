cmake_minimum_required(VERSION 3.20)
project(qylang VERSION 0.0.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Debug)
endif()

# 생성된 C 코드를 빌드할 때 쓸 Boehm GC 위치.
# 컴파일러 자체는 GC를 링크하지 않고, 드라이버가 clang에 경로만 넘긴다.
find_path(QY_GC_INCLUDE_DIR gc.h HINTS /opt/homebrew/opt/bdw-gc/include)
find_library(QY_GC_LIBRARY gc HINTS /opt/homebrew/opt/bdw-gc/lib)
if(NOT QY_GC_INCLUDE_DIR OR NOT QY_GC_LIBRARY)
  message(FATAL_ERROR "Boehm GC를 찾지 못했습니다. brew install bdw-gc 를 실행하세요.")
endif()
get_filename_component(QY_GC_LIB_DIR ${QY_GC_LIBRARY} DIRECTORY)

add_executable(qylang
  src/main.cpp
  src/driver.cpp
  src/source.cpp
  src/types.cpp
  src/diagnostic.cpp
  src/lexer.cpp
  src/ast.cpp
  src/parser.cpp
  src/sema.cpp
  src/lower.cpp
  src/ir_print.cpp
  src/codegen_c.cpp
)

target_compile_options(qylang PRIVATE -Wall -Wextra -Wpedantic)
target_compile_definitions(qylang PRIVATE
  QY_VERSION="${PROJECT_VERSION}"
  QY_RUNTIME_DIR="${CMAKE_SOURCE_DIR}/runtime"
  QY_STD_DIR="${CMAKE_SOURCE_DIR}/std"
  QY_GC_INCLUDE_DIR="${QY_GC_INCLUDE_DIR}"
  QY_GC_LIB_DIR="${QY_GC_LIB_DIR}"
)
