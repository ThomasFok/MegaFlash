cmake_minimum_required(VERSION 3.13...3.27)

#PICO_BOARD is set by command line -DPICO_BOARD=
##set(PICO_BOARD pico2_w)

#All builds share the same PICOTOOL
set(PICOTOOL_FETCH_FROM_GIT_PATH ${CMAKE_CURRENT_SOURCE_DIR}/picotool)

# initialize the SDK based on PICO_SDK_PATH
# note: this must happen before project()
include(pico_sdk_import.cmake)

project(megaflash C CXX ASM)
set(PICO_CXX_ENABLE_EXCEPTIONS 1)
set(PICO_CXX_ENABLE_RTTI 1)
set(CMAKE_C_STANDARD 17)
set(CMAKE_CXX_STANDARD 17)
pico_sdk_init()

#add source file here
add_executable(${CMAKE_PROJECT_NAME}
    main.c
    core0loop.c
    eventqueue.c
    a2bus.c
    busloop.c
    cmdhandler.c
    flash.c
    flashunitmapper.c
    mediaaccess.c
    romdisk.c  
    ramdisk.c
    usbserial.c
    filetransfer.c
    dmamemops.c
    formatter.c
    rtc.c
    misc.c
    userconfig.c
    encryption.c
    terminal.c
    slinky.c
    fpu.c
    wificonnection.c
    wifihelper.c
    wifiscannerservice.c
    ntpservice.c
    network.cpp
    udptask.cpp
    ntptask.cpp
    testwifitask.cpp
    tftptask.cpp
    tftprxtask.cpp
    tftptxtask.cpp
    tftpstate.c
    imagewriter.cpp
    u2/uthernet2.c
    u2/uthernet2_net.cpp
    u2/u2_monitor.c
    u2/u2_busaudit.c
)

#
# Embedded ROM Disk Image and Control Panel Executable Binary
#
if(NOT COGS)
	#
	#Regular Build
	#
	#Use romdisk_debug.po as ROM Disk for Debug build
	if(CMAKE_BUILD_TYPE STREQUAL "Debug")
		target_sources(${CMAKE_PROJECT_NAME} PRIVATE romdisk_debug.s)
	else()
		target_sources(${CMAKE_PROJECT_NAME} PRIVATE romdisk.s)
	endif()
	target_sources(${CMAKE_PROJECT_NAME} PRIVATE cpanel.s)
else()
	#
	#CoGS Build
	#
	target_sources(${CMAKE_PROJECT_NAME} PRIVATE romdisk_cogs.s)	
	target_sources(${CMAKE_PROJECT_NAME} PRIVATE cpanel_cogs.s)
endif()

#standard C lib printf for FPU fout() function
pico_set_printf_implementation(${CMAKE_PROJECT_NAME} compiler)

#extra file dependencies
set_source_files_properties(romdisk.s OBJECT_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/romdisk.po)
set_source_files_properties(romdisk_debug.s OBJECT_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/romdisk_debug.po)
set_source_files_properties(romdisk_cogs.s OBJECT_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/romdisk_cogs.po)
set_source_files_properties(cpanel.s  OBJECT_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/../cpanel/cpanel.bin)
set_source_files_properties(cpanel_cogs.s  OBJECT_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/../cpanel/cpanel_cogs.bin)

#to generate .uf2 file
pico_add_extra_outputs(${CMAKE_PROJECT_NAME})

#to compile .pio file
pico_generate_pio_header(${CMAKE_PROJECT_NAME}
  ${CMAKE_CURRENT_SOURCE_DIR}/a2bus_rp2350.pio
)

#include directories
target_include_directories(${CMAKE_PROJECT_NAME} PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}
)

#linked libraries
target_link_libraries(${CMAKE_PROJECT_NAME}
  pico_stdlib
  pico_multicore    
  pico_mem_ops  
  pico_aon_timer
  pico_float
  pico_double
  hardware_pio
  hardware_spi
  hardware_dma
  hardware_divider
  hardware_adc
  hardware_watchdog
  pico_cyw43_arch_lwip_poll
)

if(NOT COGS)
	#Set to 1 to overclock RP2350 CPU on regular build
	target_compile_definitions(${CMAKE_PROJECT_NAME} PRIVATE OC_RP2350=1)
endif()

#Allow setting CYW43 PIO clock divisor
target_compile_definitions(cyw43_driver_picow INTERFACE CYW43_PIO_CLOCK_DIV_DYNAMIC=1)

#
# Uhternet II
#

# Uthernet-II: The bus core's switch must not become a jump table in flash.
set_source_files_properties(uthernet2.c PROPERTIES COMPILE_OPTIONS "-fno-jump-tables")

# Uthernet II trace. Off in a normal Release build.
set(U2_IP65_CHECKPOINT "0" CACHE STRING "ip65 bisect: 0=off")
set(U2_MON_LOG_BUS "0" CACHE STRING "1=one UART line per $C0C4-$C0C7 cycle")
set(U2_IP65_TRACE_DATA "0" CACHE STRING "1=trace DATA reads after MODE=0x03")
set(U2_ETH_HEADER_TRACE "0" CACHE STRING "1=UART hex dump of STA frames")
set(U2_RX_AUDIT "0" CACHE STRING "1=RX delivery audit")
set(U2_BUS_AUDIT "0" CACHE STRING "1=[ba] bus-pipeline audit on UART0")
set(U2_BUS_AUDIT_BAUD "115200" CACHE STRING "UART baud for the audit stream")
set(U2_MISSED_CMD_SALVAGE "1" CACHE STRING "1=keep missed-command salvage")
set(U2_MACRAW_COMPAT_DROP_OLDEST "0" CACHE STRING "1=drop oldest MACRAW frame when the ring is full")
target_compile_definitions(${CMAKE_PROJECT_NAME} PRIVATE
  U2_ETH_HEADER_TRACE=${U2_ETH_HEADER_TRACE}
  U2_RX_AUDIT=${U2_RX_AUDIT}
  U2_BUS_AUDIT=${U2_BUS_AUDIT}
  U2_BUS_AUDIT_BAUD=${U2_BUS_AUDIT_BAUD}
  U2_MISSED_CMD_SALVAGE=${U2_MISSED_CMD_SALVAGE}
  U2_MACRAW_COMPAT_DROP_OLDEST=${U2_MACRAW_COMPAT_DROP_OLDEST}
)
if(U2_BUS_AUDIT STREQUAL "1")
  target_link_options(${CMAKE_PROJECT_NAME} PRIVATE -Wl,--wrap=abort -Wl,--wrap=panic)
endif()
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
  target_compile_definitions(${CMAKE_PROJECT_NAME} PRIVATE
    UTHERNET2_DEBUG=1
    U2_ACTIVITY_MONITOR=1
    U2_IP65_CHECKPOINT=${U2_IP65_CHECKPOINT}
    U2_MON_LOG_BUS=${U2_MON_LOG_BUS}
    U2_IP65_TRACE_DATA=${U2_IP65_TRACE_DATA}
    U2_MACRAW_TRACE=1
  )
endif()

#
# CoGS Build Extra Settings
#
if(COGS)
	set_target_properties(${CMAKE_PROJECT_NAME} PROPERTIES OUTPUT_NAME cogs-megaflash)

	target_compile_definitions(${CMAKE_PROJECT_NAME} PRIVATE
		COGS=1
	)

	#Additional Source Files
	target_sources(${CMAKE_PROJECT_NAME} PRIVATE 

	)
endif()



#enable stdio 
target_compile_definitions(${CMAKE_PROJECT_NAME} PRIVATE PICO_STDIO_USB_CONNECT_WAIT_TIMEOUT_MS=3000)
pico_enable_stdio_usb(${CMAKE_PROJECT_NAME} 1)
pico_enable_stdio_uart(${CMAKE_PROJECT_NAME} 1)
