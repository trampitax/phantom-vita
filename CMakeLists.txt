cmake_minimum_required(VERSION 3.20)
# phantom-vita: Phantom Hourglass on the PS Vita, on top of phantom-tracks (upstream/phantom-tracks, unmodified).
#
# Today this builds ph_bench: the recompiled game linked statically with upstream's runtime and melonDS, no window,
# driven by a save state and an input script, timing every frame. It builds for the desktop (the comparison, and
# phase 1's static link) and for the Vita (VitaSDK toolchain: -DCMAKE_TOOLCHAIN_FILE=$VITASDK/share/vita.toolchain.cmake).
#
# The game's C is not generated here: it comes from a desktop build of upstream from the player's own ROM
# (upstream/phantom-tracks/games/ph/build/<preset>/recomp_generated), as upstream's Android build does.
project(phantom_vita VERSION 0.1.0 LANGUAGES C CXX)  # (the release; builder/phantom_builder/__init__.py the same)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 11)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

if(VITA)
  # melonDS links ${CMAKE_DL_LIBS}; VitaSDK's libdl needs taiHEN's module info and SceSblSsMgr's hash call, after it:
  # at the line's very end (as eidos-vita does).
  string(APPEND CMAKE_C_STANDARD_LIBRARIES " -ltaihen_stub -lSceSblSsMgr_stub")
  string(APPEND CMAKE_CXX_STANDARD_LIBRARIES " -ltaihen_stub -lSceSblSsMgr_stub")
endif()

set(PT_DIR ${CMAKE_CURRENT_SOURCE_DIR}/upstream/phantom-tracks)
set(NTR_ENGINE_DIR ${PT_DIR}/engine)
set(NTR_GAME_DIR ${PT_DIR}/games/ph)
set(PH_SRC ${NTR_GAME_DIR}/frontend/src)
set(NTR_ENGINE_SRC ${NTR_ENGINE_DIR}/frontend/src)

set(PH_GENERATED_DIR "${NTR_GAME_DIR}/build/linux-release/recomp_generated" CACHE PATH
    "The recomp_generated folder of a desktop build of upstream (python3 scripts/build.py build --rom ...)")
if(NOT EXISTS "${PH_GENERATED_DIR}/func_table.c")
  message(FATAL_ERROR "No generated game code in ${PH_GENERATED_DIR}: build upstream from your ROM first (docs/PLAN.md)")
endif()
set(PH_GAME_OPT "-O2" CACHE STRING "Optimization flag for the recompiled game")

# ---- upstream's engine libraries, as upstream builds them (no SDL3: FFCC_BUILD_GAME off skips its download) ----
set(FFCC_BUILD_GAME OFF)
add_subdirectory(${NTR_ENGINE_DIR}/common common)
add_subdirectory(${NTR_ENGINE_DIR}/third_party third_party)
add_subdirectory(${NTR_ENGINE_DIR}/runtime runtime)

if(VITA)
  # fiber.cpp has no 32-bit ARM case (it would take ucontext, which newlib lacks): ours runs each fiber on a kernel thread (src/vita/fiber_vita_threads.cpp).
  get_target_property(rt_sources ntr_runtime SOURCES)
  list(FILTER rt_sources EXCLUDE REGEX "src/fiber\\.cpp$")
  set_property(TARGET ntr_runtime PROPERTY SOURCES ${rt_sources})
  target_sources(ntr_runtime PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/vita/fiber_vita_threads.cpp)
  target_include_directories(ntr_runtime PRIVATE ${NTR_ENGINE_DIR}/runtime/src)
endif()

# ---- the recompiled game, a static library (the Vita cannot dlopen it; ntr_game_load is called directly) ----
file(GLOB PH_GEN_SHARDS CONFIGURE_DEPENDS "${PH_GENERATED_DIR}/funcs_*.c")
option(PH_ARM9_OPT "The recompiled game rewritten by tools/arm9_opt.py: the same, faster" ON)
if(PH_ARM9_OPT)
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  set(PH_OPT_DIR ${CMAKE_CURRENT_BINARY_DIR}/arm9_opt)
  list(TRANSFORM PH_GEN_SHARDS REPLACE ".*/" "${PH_OPT_DIR}/" OUTPUT_VARIABLE PH_OPT_SHARDS)
  add_custom_command(OUTPUT ${PH_OPT_SHARDS}
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/arm9_opt.py ${PH_GENERATED_DIR} ${PH_OPT_DIR}
    DEPENDS ${PH_GEN_SHARDS} ${CMAKE_CURRENT_SOURCE_DIR}/tools/arm9_opt.py
    COMMENT "Rewriting the recompiled game (a minute or two)" VERBATIM)
  set(PH_GEN_SHARDS ${PH_OPT_SHARDS})
endif()
add_library(ph_game STATIC ${PH_GENERATED_DIR}/func_table.c ${PH_GEN_SHARDS})
target_include_directories(ph_game PRIVATE src/arm9)
target_include_directories(ph_game PRIVATE ${PH_GENERATED_DIR} ${NTR_ENGINE_DIR}/runtime/include)
target_compile_definitions(ph_game PRIVATE NTR_GAME_MODULE=1)
target_compile_options(ph_game PRIVATE -w -ffreestanding -fno-stack-protector ${PH_GAME_OPT})
if(VITA)
  # Each function apart, for the linker to put those the game plays with together (tools/order_ld.py, below).
  target_compile_options(ph_game PRIVATE -ffunction-sections)
  target_compile_options(ntr_runtime PRIVATE -ffunction-sections)
  target_compile_options(melonds_core PRIVATE -ffunction-sections)
endif()

# ---- the game's hooks (hooks.txt), upstream's own files ----
set(PH_HD_FONT_SRC ${CMAKE_CURRENT_BINARY_DIR}/hd_font_data.cpp)
add_custom_command(
  OUTPUT ${PH_HD_FONT_SRC}
  COMMAND ${CMAKE_COMMAND} -D INPUT=${NTR_ENGINE_DIR}/frontend/res/fonts/Inter-Bold.ttf
          -D OUTPUT=${PH_HD_FONT_SRC} -D NS=ph -P ${NTR_ENGINE_DIR}/cmake/EmbedFont.cmake
  DEPENDS ${NTR_ENGINE_DIR}/frontend/res/fonts/Inter-Bold.ttf ${NTR_ENGINE_DIR}/cmake/EmbedFont.cmake
  VERBATIM)

# ---- the game's ARM7 program, compiled from the same ROM (tools/arm7_gen.py); without it, it is interpreted ----
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(PH_ROM "${CMAKE_CURRENT_SOURCE_DIR}/source/zelda-ph.nds" CACHE FILEPATH "The player's own ROM, for its ARM7 program")
foreach(n RANGE 1 8)
  list(APPEND PH_ARM7_SRC ${CMAKE_CURRENT_BINARY_DIR}/arm7_program_${n}.cpp)
endforeach()
set(PH_ARM7_NONE ${CMAKE_CURRENT_BINARY_DIR}/arm7_no_program.cpp)
set(PH_ARM7_BIOS ${NTR_ENGINE_DIR}/third_party/melonDS/src/FreeBIOS_Data.h)
if(EXISTS "${PH_ROM}")
  set(PH_ARM7_ROM "${PH_ROM}")
else()
  message(WARNING "No ROM at ${PH_ROM} (PH_ROM): the ARM7's program will be interpreted, which is slower")
  set(PH_ARM7_ROM "-")
endif()
set(PH_ARM7_GEN ${CMAKE_CURRENT_SOURCE_DIR}/tools/arm7_gen.py)
add_custom_command(OUTPUT ${PH_ARM7_SRC}
  COMMAND ${Python3_EXECUTABLE} ${PH_ARM7_GEN} ${PH_ARM7_ROM} ${PH_ARM7_BIOS} ${PH_ARM7_SRC}
  DEPENDS ${PH_ARM7_GEN} ${PH_ARM7_BIOS} VERBATIM)
add_custom_command(OUTPUT ${PH_ARM7_NONE}
  COMMAND ${Python3_EXECUTABLE} ${PH_ARM7_GEN} - ${PH_ARM7_BIOS} ${PH_ARM7_NONE}
  DEPENDS ${PH_ARM7_GEN} ${PH_ARM7_BIOS} VERBATIM)
set_source_files_properties(${PH_ARM7_SRC} ${PH_ARM7_NONE} PROPERTIES COMPILE_OPTIONS "-fwrapv;-w")

# Everything of ours that does not come from the ROM: compiled once, it goes into the builder's kit (ph_kit, below)
# as it is. ph_bench is it with the ARM7's program and the recompiled game, the two things made from the player's ROM.
add_library(ph_engine OBJECT
  src/bench/bench_main.cpp src/bench/probes.cpp src/arm7/arm7.cpp src/arm7/sleep.cpp src/arm9/calls.cpp src/arm9/memory.cpp src/arm9/echo.cpp src/arm9/waves.cpp src/gx/gx.cpp src/gx/bus.cpp src/spu/spu.cpp src/gpu2d/renderer.cpp src/gpu2d/wide.cpp
  src/play/play_host.cpp src/play/breath.cpp src/play/keeper.cpp src/play/moves.cpp src/play/sea.cpp src/play/settings.cpp ${PH_SRC}/ph_actions.cpp ${PH_SRC}/ph_aim.cpp ${NTR_ENGINE_SRC}/item_aim.cpp ${NTR_ENGINE_SRC}/stroke.cpp ${NTR_ENGINE_SRC}/touch_seq.cpp
  ${PH_SRC}/ph_game.cpp ${PH_SRC}/ph_hooks.cpp ${PH_SRC}/ph_pad_hooks.cpp ${PH_SRC}/ph_text.cpp
  ${PH_SRC}/ph_warp.cpp ${PH_SRC}/ph_temple.cpp ${PH_HD_FONT_SRC})
add_executable(ph_bench ${PH_ARM7_SRC})
# (PUBLIC: the ARM7's program is compiled as everything else of ours)
target_include_directories(ph_engine PUBLIC src/bench src/play src/arm7 src/arm9 src/gx src/spu src/gpu2d ${PH_SRC} ${NTR_ENGINE_SRC} ${NTR_ENGINE_DIR}/third_party/stb)
target_compile_options(ph_engine PUBLIC -O2)
# No path of the machine that built it in what goes into the builder's kit (the asserts' __FILE__): the sources' and
# the build's folders written as relative ones. Not for what is made from the ROM, whose commands the kit carries.
foreach(t ph_engine ntr_runtime ntr_common melonds_core melonds_teakra)
  target_compile_options(${t} PRIVATE "-ffile-prefix-map=${CMAKE_CURRENT_SOURCE_DIR}/=" "-ffile-prefix-map=${CMAKE_CURRENT_BINARY_DIR}/=build/")
endforeach()
# (for their headers: the program links them itself, below)
target_link_libraries(ph_engine PRIVATE ntr_runtime melonds_core ntr_common)
# (melonDS's geometry and sound count on signed numbers that wrap around)
set_source_files_properties(src/gx/gx.cpp src/spu/spu.cpp src/arm7/arm7.cpp PROPERTIES COMPILE_OPTIONS -fwrapv)
set_source_files_properties(src/play/moves.cpp PROPERTIES COMPILE_OPTIONS -Wno-multichar)
# The runtime and melonDS call each other: listed twice for linkers that search each archive once ($<LINK_GROUP:RESCAN>
# is not offered for the Vita platform).
target_link_libraries(ph_bench PRIVATE ph_engine ph_game ntr_runtime melonds_core ntr_runtime melonds_core ntr_common)
# Our melonDS renderer (src/gpu2d) takes the runtime's GPU::SetRenderer call.
target_link_options(ph_bench PRIVATE "-Wl,--wrap=_ZN7melonDS3GPU11SetRendererEOSt10unique_ptrINS_8RendererESt14default_deleteIS2_EE")
# The profiler (src/play/profile.cpp): where the emulation's time goes in the game, by function, for the log. Its marks
# in every game function cost a little: off but for that.
option(PH_PROFILE "Sample where the recompiled game spends its time (a build for measuring)" OFF)
if(PH_PROFILE)
  target_compile_definitions(ph_game PRIVATE PH_PROFILE=1)
  target_compile_definitions(ph_engine PUBLIC PH_PROFILE=1)
  target_link_options(ph_bench PRIVATE "-Wl,--wrap=_ZN3ntr12fiber_switchEPNS_5FiberES1_")
endif()
# The DS's memories at aligned addresses (src/arm9/memory.cpp).
target_link_options(ph_bench PRIVATE "-Wl,--wrap=_ZN7melonDS3NDSC1EONS_7NDSArgsEiPv"
  "-Wl,--wrap=_ZN7melonDS3NDSC2EONS_7NDSArgsEiPv")
# The camera at sea (src/play/sea.cpp).
target_link_options(ph_bench PRIVATE "-Wl,--wrap=fn_ov000_0209d274")
# Blowing (src/play/breath.cpp).
target_link_options(ph_bench PRIVATE "-Wl,--wrap=fn_main_02015740" "-Wl,--wrap=fn_ov028_02170140")
# The echo's parts (src/arm9/echo.cpp).
target_link_options(ph_bench PRIVATE "-Wl,--wrap=fn_main_0201e6b4" "-Wl,--wrap=fn_main_0201ede8")
# The sword's button kept until the game looks, the stylus held on while cross is (src/play/moves.cpp).
target_link_options(ph_bench PRIVATE "-Wl,--wrap=ph_pad_slash" "-Wl,--wrap=ph_pad_move")
# The geometry engine on a thread of its own (src/gx/gx.cpp): the two meet before melonDS takes its state.
foreach(sym _ZN7melonDS5GPU3D6VBlankEv _ZN7melonDS5GPU3D5ResetEv _ZN7melonDS5GPU3D11DoSavestateEPNS_9SavestateE)
  target_link_options(ph_bench PRIVATE "-Wl,--wrap=${sym}")
endforeach()
# The sound mixed on a thread of its own (src/spu/spu.cpp): whatever else touches the SPU waits for it.
foreach(sym 5Read8Ej 6Read16Ej 6Read32Ej 6Write8Ejh 7Write16Ejt 7Write32Ejj 11SetPowerCntEj 7SetBiasEt 5ResetEv 4StopEv
    11DoSavestateEPNS_9SavestateE 10ReadOutputEPsi D1Ev)
  target_link_options(ph_bench PRIVATE "-Wl,--wrap=_ZN7melonDS3SPU${sym}")
endforeach()
target_link_options(ph_bench PRIVATE "-Wl,--wrap=_ZNK7melonDS3SPU13GetOutputSizeEv")
# (NDS::RunSystem takes a u64: unsigned long on 64-bit Linux, unsigned long long elsewhere.)
if(CMAKE_SIZEOF_VOID_P EQUAL 8 AND NOT WIN32)
  set(PROBE_RUN_SYSTEM _ZN7melonDS3NDS9RunSystemEm)
else()
  set(PROBE_RUN_SYSTEM _ZN7melonDS3NDS9RunSystemEy)
endif()
# The probes (src/bench/probes.cpp) wrap the melonDS functions the runtime calls, to time each part of a frame.
foreach(sym
    _ZN7melonDS5ARMv47ExecuteILNS_14CPUExecuteModeE0EEEvv
    _ZN7melonDS5GPU3D3RunEv
    _ZN7melonDS3NDS9RunTimersEj
    _ZN7melonDS3DMA3RunEv
    ${PROBE_RUN_SYSTEM}
    _ZN7melonDS3NDS9ARM9Read8Ej _ZN7melonDS3NDS10ARM9Read16Ej _ZN7melonDS3NDS10ARM9Read32Ej
    _ZN7melonDS3NDS10ARM9Write8Ejh _ZN7melonDS3NDS11ARM9Write16Ejt _ZN7melonDS3NDS11ARM9Write32Ejj
    _ZN7melonDS3NDS11ARM9IORead8Ej _ZN7melonDS3NDS12ARM9IORead16Ej _ZN7melonDS3NDS12ARM9IORead32Ej
    _ZN7melonDS3NDS12ARM9IOWrite8Ejh _ZN7melonDS3NDS13ARM9IOWrite16Ejt _ZN7melonDS3NDS13ARM9IOWrite32Ejj)
  target_link_options(ph_bench PRIVATE "-Wl,--wrap=${sym}")
endforeach()

if(VITA)
  include("$ENV{VITASDK}/share/vita.cmake" REQUIRED)
  target_sources(ph_engine PRIVATE src/vita/ui_vita.cpp src/vita/present_gl.cpp src/vita/shader_cache.cpp src/vita/sound_vita.cpp src/vita/pad_vita.cpp src/vita/melon_sync_vita.cpp
    src/gpu2d/compose.cpp src/gpu2d/fast.cpp src/gpu2d/layers.cpp src/gpu3d/render3d.cpp src/gpu3d/texture3d.cpp src/gpu3d/seam.cpp src/play/profile.cpp)
  target_include_directories(ph_engine PUBLIC src/vita src/gpu3d)
  # melonDS's semaphores and mutexes on the kernel's objects (src/vita/melon_sync_vita.cpp), in place of upstream's.
  foreach(sym
      _ZN7melonDS8Platform16Semaphore_CreateEv
      _ZN7melonDS8Platform14Semaphore_FreeEPNS0_9SemaphoreE
      _ZN7melonDS8Platform15Semaphore_ResetEPNS0_9SemaphoreE
      _ZN7melonDS8Platform14Semaphore_WaitEPNS0_9SemaphoreE
      _ZN7melonDS8Platform17Semaphore_TryWaitEPNS0_9SemaphoreEi
      _ZN7melonDS8Platform14Semaphore_PostEPNS0_9SemaphoreEi
      _ZN7melonDS8Platform12Mutex_CreateEv
      _ZN7melonDS8Platform10Mutex_FreeEPNS0_5MutexE
      _ZN7melonDS8Platform10Mutex_LockEPNS0_5MutexE
      _ZN7melonDS8Platform12Mutex_UnlockEPNS0_5MutexE
      _ZN7melonDS8Platform13Mutex_TryLockEPNS0_5MutexE
      _ZN7melonDS8Platform13Thread_CreateESt8functionIFvvEE
      )
    target_link_options(ph_bench PRIVATE "-Wl,--wrap=${sym}")
  endforeach()
  target_link_options(ph_bench PRIVATE "-Wl,--wrap=invoke_splashscreen")
  # vitaGL (LGPL-3.0) and what it needs: shaders are compiled on the console (libshacccg.suprx, which DSVita needs too).
  target_link_libraries(ph_bench PRIVATE vitaGL vitashark SceShaccCgExt mathneon SceShaccCg_stub SceGxm_stub
    SceKernelDmacMgr_stub SceCommonDialog_stub SceAppMgr_stub SceIme_stub)
  target_link_libraries(ph_bench PRIVATE SceDisplay_stub SceCtrl_stub SceTouch_stub SceAudio_stub SceSysmodule_stub ScePower_stub SceSysmem_stub SceAppUtil_stub pthread)
  # libstdc++ reaches pthread through weak references (gthr-default.h), and the linker turns a call to a weak symbol
  # nothing else links into a nop. pthread_cancel tells it threads exist (without it std::thread throws); without
  # pthread_once a function-static's guard locks a null mutex; without pthread_cond_* a condition_variable never waits.
  foreach(sym pthread_cancel pthread_once pthread_cond_wait pthread_cond_timedwait pthread_cond_signal
              pthread_cond_broadcast pthread_cond_destroy)
    target_link_options(ph_bench PRIVATE "-Wl,-u,${sym}")
  endforeach()
  # The functions the game plays with, together.
  option(PH_ORDER "Put the functions of tools/play_order.txt together in the Vita's program" ON)
  target_compile_options(ph_engine PUBLIC -ffunction-sections)
  if(PH_ORDER)
    set(PH_LD ${CMAKE_CURRENT_BINARY_DIR}/ph_order.ld)
    add_custom_command(OUTPUT ${PH_LD}
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/order_ld.py ${CMAKE_LINKER} ${CMAKE_CURRENT_SOURCE_DIR}/tools/play_order.txt ${PH_LD}
      DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tools/order_ld.py ${CMAKE_CURRENT_SOURCE_DIR}/tools/play_order.txt VERBATIM)
    add_custom_target(ph_order DEPENDS ${PH_LD})
    add_dependencies(ph_bench ph_order)
    set_target_properties(ph_bench PROPERTIES LINK_DEPENDS ${PH_LD})
    target_link_options(ph_bench PRIVATE "-Wl,-T,${PH_LD}")
  endif()
  # As eidos-vita (vitasdk/vita-toolchain issue 303): room for the SCE tables after a large code segment.
  target_link_options(ph_bench PRIVATE "-Wl,--defsym=__sce_headroom=0x10000")
  # The largest memory budget an application can ask for (about 365 MiB), as eidos-vita.
  set(PH_SFO "${VITA_MKSFOEX_FLAGS} -d ATTRIBUTE2=12")
  vita_create_self(ph_bench.self ph_bench UNSAFE)
  # Two applications from the one program: play.txt in its package makes it the game (src/play), else it is the bench.
  # (vita_create_vpk is a macro that adds to these, so each starts afresh.)
  set(VITA_MKSFOEX_FLAGS "${PH_SFO}")
  vita_create_vpk(ph_bench.vpk PHVB00001 ph_bench.self VERSION 01.00 NAME "PH bench")
  set(VITA_MKSFOEX_FLAGS "${PH_SFO}")
  file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/play.txt "play\n")
  set(PH_SYS ${CMAKE_CURRENT_SOURCE_DIR}/vita/sce_sys)
  # The Vita's own version number: raised with each release (v0.1.0: 01.01), never lowered.
  vita_create_vpk(phantom.vpk PHVT00001 ph_bench.self VERSION 01.01 NAME "Phantom Vita"
    FILE ${CMAKE_CURRENT_BINARY_DIR}/play.txt play.txt
    # Its pictures: from art/, by tools/vita_png.py.
    FILE ${PH_SYS}/icon0.png sce_sys/icon0.png
    FILE ${PH_SYS}/livearea/contents/bg.png sce_sys/livearea/contents/bg.png
    FILE ${PH_SYS}/livearea/contents/startup.png sce_sys/livearea/contents/startup.png
    FILE ${PH_SYS}/livearea/contents/template.xml sce_sys/livearea/contents/template.xml)
  # The builder's kit (tools/make_kit.py): all of the above already compiled, for tools/kit_build.py to finish from a
  # player's own ROM, on Linux or Windows. Built with: cmake --build build-vita --target ph_kit (into build-vita/kit).
  add_custom_target(ph_kit
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/make_kit.py ${CMAKE_CURRENT_BINARY_DIR}
            ${CMAKE_CURRENT_SOURCE_DIR} $ENV{VITASDK} ${CMAKE_CURRENT_BINARY_DIR}/kit
    COMMENT "The builder's kit" VERBATIM)
  add_dependencies(ph_kit phantom.vpk-vpk)
endif()

if(NOT VITA)
  # The desktop harness of GPU step 2 (docs/PLAN.md): with gpu2d=2 the bench composes each frame's 2D on the GPU
  # (GLES 3.0 with no window, through EGL) and compares it with melonDS's picture.
  target_sources(ph_engine PRIVATE src/gpu2d/compose.cpp src/gpu2d/fast.cpp src/gpu2d/layers.cpp src/desktop/gl_headless.cpp src/desktop/gpu2d_check.cpp src/desktop/shots.cpp src/desktop/arm7_trace.cpp src/desktop/gx_trace.cpp src/desktop/spu_trace.cpp
    src/gpu3d/render3d.cpp src/gpu3d/texture3d.cpp src/gpu3d/seam.cpp src/play/profile.cpp)
  target_include_directories(ph_engine PUBLIC src/desktop)
  target_compile_definitions(ph_engine PUBLIC PH_GPU2D_HARNESS=1)
  target_link_libraries(ph_bench PRIVATE EGL GLESv2)

  # A frame the Vita composed (gpu2d=3 with gpu2d_dumps), composed again here and set beside it, picture by picture.
  # The ARM7 (src/arm7) against melonDS's interpreter, over random code.
  add_executable(arm7_fuzz src/desktop/arm7_fuzz.cpp src/arm7/arm7.cpp ${PH_ARM7_NONE})
  target_include_directories(arm7_fuzz PRIVATE src/arm7)
  target_compile_options(arm7_fuzz PRIVATE -O2 -fwrapv)
  target_link_libraries(arm7_fuzz PRIVATE melonds_core ntr_runtime melonds_core ntr_common)
  add_executable(gpu2d_replay src/desktop/gpu2d_replay.cpp src/gpu2d/compose.cpp src/gpu2d/fast.cpp src/gpu2d/layers.cpp src/gpu2d/wide.cpp src/desktop/gl_headless.cpp)
  target_include_directories(gpu2d_replay PRIVATE src/gpu2d src/desktop)
  target_link_libraries(gpu2d_replay PRIVATE EGL GLESv2)
endif()
