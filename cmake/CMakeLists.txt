cmake_minimum_required(VERSION 3.16)

set(MODULE_NAME         apple_cpld)
set(RTL_MODEL_MMU       VMMU)
set(RTL_MODEL_IOU       VIOU)
set(RTL_MODEL           Vsystem)

#set(RTL_MODEL_TB        VIOU_MMU_tb)
set(RTL_MODEL_TB        Vcpld_top)

#set(RTL_TB_OBJ_DIR      ../rtl/apple_fpga/rtl_IOU_MMU_TB/obj_dir)
set(RTL_TB_OBJ_DIR      ../rtl/build/apple_fpga/rtl_single/obj_dir)

set(RTL_MMU_OBJ_DIR     ../rtl_MMU_v2/obj_dir)
set(RTL_IOU_OBJ_DIR     ../rtl_IOU_v2/obj_dir)
set(VERILATOR_INC       /home/marcio/Tools/verilator/include)

#find_package(SDL2 REQUIRED)

add_definitions(-D_USE_SCREEN_WIDTH=1280)
add_definitions(-D_USE_SCREEN_HEIGHT=800)
add_definitions(-DTIMA_USE_CONFIG)
add_definitions(-DMAC_OS_EMULATOR)
add_definitions(-D_USE_LINUX)
#add_definitions(-DSPLIT_CPLD)

add_compile_options(-Wno-sign-compare)


add_definitions("-Wall")

set(SOURCE_FILES        ../emulators/apple_iie/emulators/apple_iie/cpld/rtl_model.cpp
                        ../emulators/apple_iie/emulators/apple_iie/cpld/rtl_interface.cpp
                        ../emulators/apple_iie/emulators/apple_iie/cpld/rtl_cpu_bus.cpp
                        ../emulators/apple_iie/emulators/apple_iie/cpld/rtl_memory_bus.cpp
                        ../emulators/apple_iie/emulators/apple_iie/cpld/rtl_interconnect.cpp
                        ../emulators/apple_iie/emulators/apple_iie/cpld/rtl_spi_slave.cpp
                        
                        #../self_test/rtl_self_test.cpp
                        #../self_test/rtl_self_test_MMU.cpp
                        #../self_test/rtl_self_test_CPLD.cpp

                        ../emulators/apple_iie/emulator/onboard/board.c
                        ../emulators/apple_iie/emulator/onboard/board_service.c
                        ../emulators/apple_iie/emulator/onboard/rom_firmware.c
                        ../emulators/apple_iie/emulator/onboard/keyboard_controller.c
                        ../emulators/apple_iie/emulator/onboard/spi_controller.c
                        ../emulators/apple_iie/emulator/onboard/memory_controller.c
                        ../emulators/apple_iie/emulator/onboard/rom_backing.c
                        ../emulators/apple_iie/emulator/onboard/boot_stage1_stream.c
                        ../emulators/apple_iie/emulator/onboard/boot_stage1_controller.c
                        ../emulators/apple_iie/emulator/onboard/rom_download_stream.c
                        ../emulators/apple_iie/emulator/onboard/rom_download_controller.c
                        ../emulators/apple_iie/emulator/onboard/iomem_controller.c
                        ../emulators/apple_iie/emulator/onboard/harddrive_controller.c
                        ../emulators/apple_iie/emulator/onboard/onboard_transport.c

                        ../emulators/apple_iie/emulator/rtl_cpu_65816/rtl_cpu_65816.c

                        ../emulators/apple_iie/emulator/rtl_video_ctrl/rtl_video.c
                        ../emulators/apple_iie/emulator/rtl_video_ctrl/mmu_controller.c
                        ../emulators/apple_iie/emulator/rtl_video_ctrl/sw_switch.c

                        ../emulators/apple_iie/emulator/slot_peripherals/hard_drive.c
                        ../emulators/apple_iie/emulator/slot_peripherals/disc_drive.c

                        ../emulators/apple_iie/emulator/disasm_65816/disasm_816.c

                        ../emulators/apple_iie/source/app_emulator.c
                        ../emulators/apple_iie/source/input_drv.c
                        ../emulators/apple_iie/source/filesys_drv.c

                        ../host_common/graphics/draw.c
                        ../host_common/graphics/graphics.c
                        ../host_common/graphics/font_4x6.c
                        ../host_common/graphics/font_8x8.c
                        ../host_common/graphics/font_12x16.c

                        ../host_common/sdl_library/sdl_input.c
                        ../host_common/sdl_library/sdl_main.c
                        ../host_common/sdl_library/sdl_mouse.c
                        ../host_common/sdl_library/sdl_window.c

                        ../host_common/drivers/lcd_driver.c
                        ../host_common/drivers/mouse_driver.c
                        ../host_common/drivers/keyraw_driver.c

                        ../host_common/system/system_timer.c
                        ../host_common/system/t_threads.c
                        ../host_common/system/heap_mngr.c

                        ../host_common/framework/buffer.c
                        ../host_common/framework/timer.c

                        ../emulators/apple_iie/xa_embedded/asm_embedded.c
                        ../emulators/apple_iie/xa_embedded/xa.c
                        ../emulators/apple_iie/xa_embedded/xaa.c
                        ../emulators/apple_iie/xa_embedded/xacharset.c
                        ../emulators/apple_iie/xa_embedded/xal.c
                        ../emulators/apple_iie/xa_embedded/xao.c
                        ../emulators/apple_iie/xa_embedded/xap.c
                        ../emulators/apple_iie/xa_embedded/xar.c
                        ../emulators/apple_iie/xa_embedded/xar2.c
                        ../emulators/apple_iie/xa_embedded/xat.c
                        ../emulators/apple_iie/xa_embedded/xau.c
                    )

include_directories(    ${VERILATOR_INC}
                        ${VERILATOR_INC}/vltstd
                        #${RTL_OBJ_DIR}
                        ${RTL_TB_OBJ_DIR}
                        #${RTL_MMU_OBJ_DIR}
                        #${RTL_IOU_OBJ_DIR}
                        ${SDL2_INCLUDE_DIR}
                        #/home/marcio/Projects/GIT_Dev/SDL/build/include
                        #/home/marcio/Projects/GIT_Dev/SDL/build/include/SDL2

                        ../
                        ../host_common/graphics
                        ../host_common/system
                        ../host_common/framework
                        ../host_common/drivers
                        ../host_common/sdl_library
                        ../emulators/apple_iie/xa_embedded

                        ../emulators/apple_iie/emulator/rtl_video_ctrl
                        ../emulators/apple_iie/emulator/rtl_cpu_65816
                        ../emulators/apple_iie/emulator/onboard
                        ../emulators/apple_iie/emulator/slot_peripherals

                        ../emulators/apple_iie/emulator/rtl_cpu_65816
                        ../emulators/apple_iie/emulator/rtl_video_ctrl

                        ../emulators/apple_iie/emulator/disasm_65816
                        ../emulators/apple_iie/emulator

                        ../emulators/apple_iie/source
                        ../self_test
                        ../emulators/apple_iie/emulators/apple_iie/cpld

                        )

link_directories(       /home/marcio/Projects/GIT_Dev/SDL/build
                        #${RTL_MMU_OBJ_DIR}
                        #${RTL_IOU_OBJ_DIR}
                        #${RTL_OBJ_DIR}
                        ${RTL_TB_OBJ_DIR}
                                            )


project(${MODULE_NAME})
add_executable(${MODULE_NAME} ${SOURCE_FILES})
#target_link_libraries(${MODULE_NAME} ${RTL_MODEL_IOU} ${RTL_MODEL_MMU} verilated SDL2 m dl)
#target_link_libraries(${MODULE_NAME} ${RTL_MODEL} verilated SDL2 m dl)
target_link_libraries(${MODULE_NAME} ${RTL_MODEL_TB} verilated SDL2 m dl)

#add_custom_target   (   build_rtl_TB ALL
#                        COMMAND ./build.sh IOU_MMU_tb.v
#                        WORKING_DIRECTORY ${CMAKE_HOME_DIRECTORY}/../rtl/apple_fpga/rtl_IOU_MMU_TB
#                        COMMENT "Build RTL"
#                    )

#add_custom_target   (   build_rtl_MMU ALL
#                        COMMAND ./build.sh MMU.v
#                        WORKING_DIRECTORY ${CMAKE_HOME_DIRECTORY}/../rtl_MMU
#                        COMMENT "Build RTL MMU"
#                    )

#add_custom_target   (   build_rtl_IOU ALL
#                        COMMAND ./build.sh IOU.v
#                        WORKING_DIRECTORY ${CMAKE_HOME_DIRECTORY}/../rtl_IOU
#                        COMMENT "Build RTL IOU"
#                    )

#add_dependencies    (   ${MODULE_NAME} build_rtl_TB build_rtl_MMU build_rtl_IOU )

