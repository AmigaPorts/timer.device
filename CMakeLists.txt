# SPDX-License-Identifier: MPL-2.0
cmake_minimum_required(VERSION 3.14.0)
project(timer.device LANGUAGES C VERSION 47.2)

set(CMAKE_MODULE_PATH "${PROJECT_SOURCE_DIR}/cmake")

include(CPM-init)
get_verstring(VERSTRING)

if(NOT TARGET devicetree)
    CPMGetPackage(devicetree.resource)
endif()
if(AMIGAOS4 AND NOT TARGET apic)
    CPMGetPackage(apic.intc)
endif()

if(CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
    set(CMAKE_INSTALL_PREFIX "${CMAKE_SOURCE_DIR}/install" CACHE PATH "Install path" FORCE)
endif()

add_library(timer_hardware STATIC src/hpet.c)
target_include_directories(timer_hardware PUBLIC include/private)
target_link_libraries(timer_hardware PRIVATE devicetree)
target_compile_options(timer_hardware PRIVATE -O2 -ffreestanding -fno-common -Wall -Wextra -Werror)

if(AMIGAOS4)
    target_sources(timer_hardware PRIVATE
        src/devicetree_address.c
        src/os4/clock.c
        src/os4/alarm.c
        src/os4/device.c
        src/os4/interface.c
        src/os4/io.c
        src/os4/schedule.c
        src/os4/wake.c
    )
    target_link_libraries(timer_hardware PRIVATE apic gcc)
    target_compile_options(timer_hardware PRIVATE -fno-pic -msdata=none
        -fno-unwind-tables -fno-asynchronous-unwind-tables)
    add_subdirectory(src/os4)
    return()
endif()

if(NOT TARGET interrupt)
    set(INTERRUPT_SDK_ONLY ON)
    CPMGetPackage(interrupt.library)
    unset(INTERRUPT_SDK_ONLY)
endif()

target_sources(timer_hardware PRIVATE src/hpet_interrupt.c)
target_link_libraries(timer_hardware PRIVATE interrupt)
target_compile_options(timer_hardware PRIVATE -m68040 -fomit-frame-pointer -fno-builtin)

add_executable(timer.device src/main.c src/devicetree_address.c)

target_compile_definitions(timer.device PRIVATE
    VERSION_STRING="${VERSTRING}"
    LIBRARY_VERSION=${PROJECT_VERSION_MAJOR}
    LIBRARY_REVISION=${PROJECT_VERSION_MINOR}
    LIBRARY_NAME="${PROJECT_NAME}"
)
target_compile_options(timer.device PRIVATE -Os -m68040 -fomit-frame-pointer
    -ffreestanding -fno-builtin -fno-common -Wall -Wextra -Werror)
set_property(TARGET timer.device APPEND PROPERTY LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/ldscript.lds")
target_link_options(timer.device PRIVATE -nostdlib -nostartfiles -s
    "-Wl,-T${CMAKE_CURRENT_SOURCE_DIR}/ldscript.lds"
    "-Wl,-Map,${CMAKE_CURRENT_BINARY_DIR}/timer.device.map")
target_link_libraries(timer.device PRIVATE timer_hardware devicetree interrupt)

check_rom(timer.device timer.device)
bin_to_header(timer.device)

add_executable(hpet_messages EXCLUDE_FROM_ALL tests/hpet_messages.c src/devicetree_address.c)
target_link_libraries(hpet_messages PRIVATE timer_hardware devicetree)
target_compile_options(hpet_messages PRIVATE -O2 -m68040 -fomit-frame-pointer -Wall -Wextra -Werror)
target_link_options(hpet_messages PRIVATE -m68040)

add_project_info(
    "HPET timer.device for AmigaOS 3.x"
    "marlon@amigadev.com (Marlon Beijer)"
    "driver/other"
    "m68k-amigaos"
)
add_aminet_readme_generator(timer.device "timer.device.readme")

install(PROGRAMS ${CMAKE_CURRENT_BINARY_DIR}/timer.device DESTINATION Devs)
install(FILES LICENSE DESTINATION Developer)
