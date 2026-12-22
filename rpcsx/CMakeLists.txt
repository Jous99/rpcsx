add_library(standalone-config INTERFACE)
target_include_directories(standalone-config INTERFACE orbis-kernel-config host/include)
add_library(orbis::kernel::config ALIAS standalone-config)

if(WIN32)
  # Keep <windows.h> and the CRT from defining macros that clash with names in
  # the kernel (min/max, OVERFLOW, DOMAIN, ...).
  target_compile_definitions(standalone-config INTERFACE
    NOMINMAX WIN32_LEAN_AND_MEAN _CRT_DECLARE_NONSTDC_NAMES=0)
endif()

add_subdirectory(cpu)

if((LINUX OR WIN32) AND WITH_PS4)
  if(LINUX)
    find_package(libunwind REQUIRED)
    find_package(sox REQUIRED)
    find_package(ALSA REQUIRED)
  endif()

  add_subdirectory(gpu)
  add_subdirectory(core)

  add_executable(rpcsx
    audio/AudioDevice.cpp

    iodev/a53io.cpp
    iodev/blockpool.cpp
    iodev/bt.cpp
    iodev/camera.cpp
    iodev/cd.cpp
    iodev/console.cpp
    iodev/hdd.cpp
    iodev/dce.cpp
    iodev/dipsw.cpp
    iodev/dmem.cpp
    iodev/gc.cpp
    iodev/hid.cpp
    iodev/hmd_3da.cpp
    iodev/hmd_cmd.cpp
    iodev/hmd_mmap.cpp
    iodev/hmd_snsr.cpp
    iodev/hmd2_cmd.cpp
    iodev/hmd2_imu.cpp
    iodev/hmd2_gen_data.cpp
    iodev/hmd2_gaze.cpp
    iodev/icc_configuration.cpp
    iodev/mbus.cpp
    iodev/metadbg.cpp
    iodev/notification.cpp
    iodev/npdrm.cpp
    iodev/nsid_ctl.cpp
    iodev/null.cpp
    iodev/rng.cpp
    iodev/sbl_srv.cpp
    iodev/shm.cpp
    iodev/urandom.cpp
    iodev/xpt.cpp
    iodev/zero.cpp
    iodev/aout.cpp
    iodev/av_control.cpp
    iodev/hdmi.cpp
    iodev/mbus_av.cpp
    iodev/scanin.cpp
    iodev/s3da.cpp
    iodev/gbase.cpp
    iodev/devstat.cpp
    iodev/devact.cpp
    iodev/devctl.cpp
    iodev/uvd.cpp
    iodev/vce.cpp
    iodev/evlg.cpp
    iodev/srtc.cpp
    iodev/sshot.cpp
    iodev/lvdctl.cpp
    iodev/icc_power.cpp
    iodev/icc_fan.cpp
    iodev/cayman_reg.cpp

    main.cpp
    AudioOut.cpp
    vm.cpp
    ops.cpp
    linker.cpp
    io-device.cpp
    inet-socket.cpp
    vfs.cpp
    ipmi.cpp
    fault.cpp
  )

  # Host-specific parts (see rpcsx/host).
  if(LINUX)
    target_sources(rpcsx PRIVATE
      audio/AlsaDevice.cpp
      backtrace.cpp
      host/linux/signals.cpp
      host/linux/thread.cpp
    )
  elseif(WIN32)
    target_sources(rpcsx PRIVATE
      audio/WasapiDevice.cpp
      host/windows/backtrace.cpp
      host/windows/entry.cpp
      host/windows/signals.cpp
      host/windows/thread.cpp
    )
    # Stack traces name host frames with DbgHelp.
    target_link_libraries(rpcsx PRIVATE dbghelp ws2_32 iphlpapi ole32 winmm)
    # Reserves guest memory before the C runtime starts (see entry.cpp).
    target_link_options(rpcsx PRIVATE "LINKER:/ENTRY:rpcsxEntry")
    # Guest syscalls run on the host stack of their thread (see
    # host/windows/thread.cpp); reserve 16 MiB per thread like the Linux
    # signal stacks instead of the 1 MiB default.
    target_link_options(rpcsx PRIVATE "LINKER:/STACK:16777216")
  endif()

  # /dev/ajm decodes audio with FFmpeg when the build has it.
  if(TARGET ffmpeg::avcodec)
    target_sources(rpcsx PRIVATE iodev/ajm.cpp)
    target_link_libraries(rpcsx PUBLIC
      ffmpeg::avcodec
      ffmpeg::swresample
      ffmpeg::avutil
    )
  else()
    target_sources(rpcsx PRIVATE iodev/ajm-unavailable.cpp)
  endif()

  target_base_address(rpcsx 0x0000070000000000)
  target_compile_options(rpcsx PRIVATE "-mfsgsbase")
  set_target_properties(rpcsx PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
  install(TARGETS rpcsx RUNTIME DESTINATION bin)

  target_include_directories(rpcsx PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(rpcsx
  PUBLIC
    Atrac9
    rpcsx-gpu
    orbis::kernel
    rx
    libcrypto
    xbyak::xbyak
    rpcsx-core
  )

  if(LINUX)
    target_link_libraries(rpcsx PUBLIC
      libunwind::unwind-x86_64
      sox::sox
      ALSA::ALSA
    )
    target_compile_definitions(rpcsx PRIVATE RPCSX_HAS_SOX)
  endif()
endif()

