cmake_minimum_required(VERSION 3.20)
project(qylang VERSION 0.0.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Debug)
endif()

# 실행 파일을 링크할 때 쓸 Boehm GC 위치.
# 컴파일러 자체는 GC를 링크하지 않고, 드라이버가 clang에 경로만 넘긴다.
# macOS는 Homebrew 경로를, Linux는 시스템 기본 경로(/usr/include, /usr/lib/...)를 찾는다.
# 다른 곳에 설치했다면 -DCMAKE_PREFIX_PATH=<설치 경로>로 알려 준다.
find_path(QY_GC_INCLUDE_DIR gc.h
  HINTS /opt/homebrew/opt/bdw-gc/include /usr/local/opt/bdw-gc/include)
find_library(QY_GC_LIBRARY gc
  HINTS /opt/homebrew/opt/bdw-gc/lib /usr/local/opt/bdw-gc/lib)
if(NOT QY_GC_INCLUDE_DIR OR NOT QY_GC_LIBRARY)
  if(APPLE)
    message(FATAL_ERROR "Boehm GC not found. Run: brew install bdw-gc")
  else()
    message(FATAL_ERROR "Boehm GC not found. "
      "Run sudo apt install libgc-dev (Debian/Ubuntu), sudo dnf install gc-devel (Fedora), "
      "or sudo pacman -S gc (Arch).")
  endif()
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
  src/sema/sema.cpp
  src/sema/decls.cpp
  src/sema/completion.cpp
  src/sema/names.cpp
  src/sema/infer.cpp
  src/sema/fns.cpp
  src/sema/stmts.cpp
  src/sema/exprs.cpp
  src/sema/calls.cpp
  src/sema/patterns.cpp
  src/sema/exhaustive.cpp
  src/lower.cpp
  src/ir_print.cpp
  src/codegen_llvm.cpp
  src/json.cpp
  src/lsp.cpp
)

# 코드 생성은 LLVM으로 한다(D9). LLVM 개발 패키지가 꼭 필요하다.
# Debian/Ubuntu는 sudo apt install llvm-dev, macOS는 brew install llvm. 다른 곳에 있으면 -DLLVM_DIR=<.../lib/cmake/llvm>.
# LLVMConfig.cmake가 LibEdit을 찾으며 C 헤더 검사(check_include_file)를 한다(Homebrew LLVM 23).
# C를 켜 두지 않으면 처음 설정할 때 "try_compile() works only for enabled languages"로 실패한다
enable_language(C)
find_package(LLVM CONFIG QUIET
  HINTS /usr/lib/llvm-21/lib/cmake/llvm /opt/homebrew/opt/llvm/lib/cmake/llvm /usr/local/opt/llvm/lib/cmake/llvm)
if(NOT LLVM_FOUND)
  if(APPLE)
    message(FATAL_ERROR "LLVM not found. Run: brew install llvm")
  else()
    message(FATAL_ERROR "LLVM not found. Run sudo apt install llvm-dev (Debian/Ubuntu), "
      "or pass -DLLVM_DIR=<.../lib/cmake/llvm>.")
  endif()
endif()
message(STATUS "LLVM ${LLVM_PACKAGE_VERSION}: ${LLVM_DIR}")
# src/sema/ 같은 하위 폴더의 파일도 "ast.hpp"처럼 src/ 기준으로 include 한다
target_include_directories(qylang PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_include_directories(qylang SYSTEM PRIVATE ${LLVM_INCLUDE_DIRS})
separate_arguments(QY_LLVM_DEFS NATIVE_COMMAND ${LLVM_DEFINITIONS})
target_compile_definitions(qylang PRIVATE ${QY_LLVM_DEFS})
if(LLVM_LINK_LLVM_DYLIB OR TARGET LLVM)
  target_link_libraries(qylang PRIVATE LLVM)
else()
  llvm_map_components_to_libnames(QY_LLVM_LIBS core support passes target native)
  target_link_libraries(qylang PRIVATE ${QY_LLVM_LIBS})
endif()

target_compile_options(qylang PRIVATE -Wall -Wextra -Wpedantic)
target_compile_definitions(qylang PRIVATE
  QY_VERSION="${PROJECT_VERSION}"
  QY_RUNTIME_DIR="${CMAKE_SOURCE_DIR}/runtime"
  QY_STD_DIR="${CMAKE_SOURCE_DIR}/std"
  QY_GC_INCLUDE_DIR="${QY_GC_INCLUDE_DIR}"
  QY_GC_LIB_DIR="${QY_GC_LIB_DIR}"
)
