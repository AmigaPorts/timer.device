# SPDX-License-Identifier: MPL-2.0
set(PROJECT_VERSION_MAJOR 53)
set(PROJECT_VERSION_MINOR 0)
get_verstring(VERSTRING)

add_executable(hpet.timer.kmod resident.c memory.c)
target_link_libraries(hpet.timer.kmod PRIVATE timer_hardware gcc)
target_include_directories(hpet.timer.kmod PRIVATE ${PROJECT_SOURCE_DIR}/include/private)
target_compile_definitions(hpet.timer.kmod PRIVATE
    VERSION_STRING="${VERSTRING}"
    LIBRARY_VERSION=${PROJECT_VERSION_MAJOR} LIBRARY_REVISION=${PROJECT_VERSION_MINOR}
    LIBRARY_NAME="${PROJECT_NAME}")
target_compile_options(hpet.timer.kmod PRIVATE -O2 -ffreestanding -fno-common -fno-pic -msdata=none
    -fno-unwind-tables -fno-asynchronous-unwind-tables -Wall -Wextra -Werror)
target_link_options(hpet.timer.kmod PRIVATE -nostdlib -nostartfiles -Wl,--emit-relocs,-e,0
    -Wl,-T${CMAKE_CURRENT_SOURCE_DIR}/module.lds)
set_target_properties(hpet.timer.kmod PROPERTIES LINK_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/module.lds)

install(TARGETS hpet.timer.kmod RUNTIME DESTINATION Kickstart)
