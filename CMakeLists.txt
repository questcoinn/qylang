cmake_minimum_required(VERSION 3.20)
project(qylang VERSION 0.2.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Debug)
endif()

# Boehm GC 위치. 런타임 라이브러리를 컴파일할 때 헤더를 쓰고, 실행 파일을 링크할 때
# 라이브러리 폴더에 libgc.a가 없으면 이 라이브러리를 쓴다. 컴파일러 자체는 GC를 링크하지 않는다.
# macOS는 Homebrew 경로를, Linux는 시스템 기본 경로(/usr/include, /usr/lib/...)를 찾는다.
# 다른 곳에 설치했다면 -DCMAKE_PREFIX_PATH=<설치 경로>로 알려 준다.
find_path(QY_GC_INCLUDE_DIR gc.h
  HINTS /opt/homebrew/opt/bdw-gc/include /usr/local/opt/bdw-gc/include)
find_library(QY_GC_LIBRARY gc
  HINTS /opt/homebrew/opt/bdw-gc/lib /usr/local/opt/bdw-gc/lib)
if(NOT QY_GC_INCLUDE_DIR OR NOT QY_GC_LIBRARY)
  if(APPLE)
    message(FATAL_ERROR "Boehm GC not found. Run: brew install bdw-gc")
  elseif(WIN32)
    message(FATAL_ERROR "Boehm GC not found. Run in the MSYS2 CLANG64 shell: "
      "pacman -S mingw-w64-clang-x86_64-gc")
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

# 코드 생성은 LLVM으로 한다(D9). LLVM은 23.1 하나로 고정한다(D10). 설치 방법은 docs/development.md.
# LLVMConfig.cmake가 C 헤더 검사를 하므로(Homebrew LLVM 23) C를 먼저 켠다
enable_language(C)
set(QY_LLVM_VERSION 23.1)
find_package(LLVM ${QY_LLVM_VERSION} CONFIG QUIET
  HINTS /usr/lib/llvm-23/lib/cmake/llvm
        /opt/homebrew/opt/llvm@23/lib/cmake/llvm /opt/homebrew/opt/llvm/lib/cmake/llvm
        /usr/local/opt/llvm@23/lib/cmake/llvm /usr/local/opt/llvm/lib/cmake/llvm)
if(NOT LLVM_FOUND)
  message(FATAL_ERROR "LLVM ${QY_LLVM_VERSION} not found. See docs/development.md for how to install it, "
    "or pass -DLLVM_DIR=<.../lib/cmake/llvm>.")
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

# 윈도우에서 명령행 인자와 파일 경로를 UTF-8로 받게 하는 매니페스트를 넣는다
if(WIN32)
  enable_language(RC)
  target_sources(qylang PRIVATE src/windows/qylang.rc)
  # 윈도우의 기본 스택은 1MB다. 깊이 중첩된 소스도 읽을 수 있게 Linux의 기본값 8MB로 늘린다
  target_link_options(qylang PRIVATE -Wl,--stack,8388608)
endif()

target_compile_options(qylang PRIVATE -Wall -Wextra -Wpedantic)
target_compile_definitions(qylang PRIVATE
  QY_VERSION="${PROJECT_VERSION}"
  # 빌드 폴더에서 실행할 때만 저장소를 라이브러리 폴더로 쓴다(docs/internals/pipeline.md#라이브러리-폴더)
  QY_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
  QY_BUILD_DIR="${CMAKE_CURRENT_BINARY_DIR}"
  QY_GC_LIB_DIR="${QY_GC_LIB_DIR}"
)

# 런타임 라이브러리(docs/internals/pipeline.md#드라이버). 일반 빌드용 libqyrt.a와 -g 빌드용 libqyrt_g.a를
# 빌드 폴더의 runtime/에 만든다. 프로그램을 빌드할 때마다 런타임을 컴파일하지 않으려는 것이다.
# C 옵션은 컴파일러의 빌드 종류(Debug, Release)와 상관없이 아래에 적은 것만 쓴다
foreach(cfg DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
  set(CMAKE_C_FLAGS_${cfg} "")
endforeach()
foreach(variant qyrt qyrt_g)
  add_library(${variant} STATIC runtime/qy_runtime.c runtime/qy_runtime_llvm.c)
  target_include_directories(${variant} PRIVATE ${QY_GC_INCLUDE_DIR})
  set_target_properties(${variant} PROPERTIES ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/runtime)
  add_dependencies(qylang ${variant})
endforeach()
target_compile_options(qyrt PRIVATE -std=c11 -O2)
target_compile_options(qyrt_g PRIVATE -std=c11 -O0 -g)

# 설치 묶음: cmake --install build --prefix <폴더>
# <폴더>/bin/qylang과 라이브러리 폴더 <폴더>/lib/qylang/을 만든다(docs/internals/pipeline.md#라이브러리-폴더)
install(TARGETS qylang RUNTIME DESTINATION bin)
install(DIRECTORY std/ DESTINATION lib/qylang/std)
install(TARGETS qyrt qyrt_g ARCHIVE DESTINATION lib/qylang/runtime)
# GC는 정적 라이브러리가 있을 때만 넣는다. 공유 라이브러리만 있으면 만든 실행 파일이 그 파일을 찾아야 해서
# 묶음에 넣어도 혼자 돌지 않는다. 이때는 빌드할 때 찾은 GC를 쓴다
if(EXISTS "${QY_GC_LIB_DIR}/libgc.a")
  install(FILES "${QY_GC_LIB_DIR}/libgc.a" DESTINATION lib/qylang/runtime)
endif()
# 설치한 qylang이 LLVM 공유 라이브러리를 빌드할 때와 같은 곳에서 찾게 한다.
# CMake는 설치할 때 빌드용 RPATH를 지우므로, Linux에서 /usr/lib/llvm-23/lib 같은 경로를 잃는다
set_target_properties(qylang PROPERTIES INSTALL_RPATH_USE_LINK_PATH TRUE)
