
cmake_minimum_required(VERSION 3.28)

set(CMAKE_CXX_STANDARD 20)

add_executable(aes42hat)

# sodaCat-generated register headers.  Each generate_header() call emits a
# .hpp header plus a .cppm module wrapper into <build>/<namespace>/ and adds
# both to the target; the chip model pulls in its peripheral blocks and,
# via `inherits:`, the LPC86x subfamily model carrying the clock tree.
generate_header(aes42hat cxx TI/SRC4392 .hpp)
generate_header(aes42hat cxx ARM/NVIC .hpp)
generate_header(aes42hat cxx NXP/LPC8/LPC86x/LPC865 .hpp)

# GCC needs the standard library headers used by modules as header units.
target_compile_options(aes42hat PRIVATE -fmodules-ts)
build_system_header_units(aes42hat
    algorithm array bit cassert cstddef cstdint cstring
    initializer_list iterator span string_view
    type_traits utility variant version)

target_include_directories(aes42hat PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_BINARY_DIR}     # for generated headers
    ${SODACAT_LOCAL_DIR}            # for headers that come with the generator
)

set_target_properties(aes42hat PROPERTIES
    LINK_DEPENDS "${CMAKE_SOURCE_DIR}/linker/lpc865.ld"
)

target_link_options(aes42hat PRIVATE
    -T${CMAKE_SOURCE_DIR}/linker/lpc865.ld
    -nostartfiles
    -Wl,--gc-sections
)

target_sources(aes42hat PUBLIC
    FILE_SET CXX_MODULES
    BASE_DIRS "${CMAKE_CURRENT_SOURCE_DIR}"
    FILES
        handler.cppm
        nvic_drv.cppm
        utility.cppm
        stackring.cppm
        queuering.cppm
        usart_drv.cppm
        pint_drv.cppm
        dma_drv.cppm
        ftm_drv.cppm
        i2c_tgt_drv.cppm
        wkt_drv.cppm
        spi_drv.cppm
        spi_queue.cppm
        src4392_drv.cppm
        channel.cppm
        clkmgr.cppm
        srcbus.cppm
        svcreq.cppm
        console.cppm
        remote.cppm
        phantom.cppm
        phase.cppm
        pll.cppm
        boardctl.cppm
        wclk.cppm
        rclk.cppm
        rclkmeter.cppm
)

target_sources(aes42hat PUBLIC
    nvic_drv.cpp
    channel.cpp
    clkmgr.cpp
    dma_drv.cpp
    ftm_drv.cpp
    handler.cpp
    i2c_tgt_drv.cpp
    pint_drv.cpp
    spi_drv.cpp
    spi_queue.cpp
    srcbus.cpp
    wclk.cpp
    rclk.cpp
    rclkmeter.cpp
    svcreq.cpp
    console.cpp
    remote.cpp
    phantom.cpp
    phase.cpp
    pll.cpp
    boardctl.cpp
    src4392_drv.cpp 
    usart_drv.cpp
    wkt_drv.cpp
    startup.cpp
    main.cpp
)
