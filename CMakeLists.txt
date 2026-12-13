cmake_minimum_required(VERSION 3.16)
project(rom_transfer LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(RT_BUILD_APP   "Compila o app SDL2" ON)
option(RT_BUILD_TESTS "Compila os testes (host)" ON)

# Nucleo sem SDL: testavel no host com diretorios temporarios.
add_library(rt_core STATIC
  src/StorageDetector.cpp
  src/RomCatalog.cpp
  src/PortMasterCatalog.cpp
  src/PartitionMounter.cpp
  src/CopyEngine.cpp
  src/TransferQueue.cpp
  src/Util.cpp)
target_include_directories(rt_core PUBLIC src)
target_compile_options(rt_core PRIVATE -Wall -Wextra)
find_package(Threads REQUIRED)
target_link_libraries(rt_core PUBLIC Threads::Threads)

if(RT_BUILD_APP)
  if(CMAKE_CROSSCOMPILING)
    # sysroot do dispositivo (nao usar SDL2 do host)
    set(SDL2_INCLUDE_DIRS ${CMAKE_SYSROOT}/usr/include/SDL2 ${CMAKE_SYSROOT}/usr/include/aarch64-linux-gnu)
    set(SDL2_LIBRARIES ${CMAKE_SYSROOT}/usr/lib/aarch64-linux-gnu/libSDL2-2.0.so.0)
  else()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(SDL2 REQUIRED sdl2)
  endif()
  add_executable(romtransfer src/main.cpp src/GamepadInput.cpp src/UserInterface.cpp)
  target_compile_options(romtransfer PRIVATE -Wall -Wextra)
  target_include_directories(romtransfer PRIVATE ${SDL2_INCLUDE_DIRS})
  target_link_libraries(romtransfer PRIVATE rt_core ${SDL2_LIBRARIES})
  if(CMAKE_CROSSCOMPILING)
    # Binario enxuto para o dispositivo.
    target_link_options(romtransfer PRIVATE -Wl,--gc-sections -s)
  endif()
endif()

if(RT_BUILD_TESTS AND NOT CMAKE_CROSSCOMPILING)
  enable_testing()
  add_executable(rt_tests tests/test_main.cpp)
  target_link_libraries(rt_tests PRIVATE rt_core)
  target_compile_options(rt_tests PRIVATE -Wall -Wextra)
  add_test(NAME rt_tests COMMAND rt_tests)
endif()
