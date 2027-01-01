cmake_minimum_required(VERSION 3.20)
project(GowARecomp
    VERSION 0.1.0
    LANGUAGES C CXX
    DESCRIPTION "God of War: Ascension (PS3, NPUA80918) static recompilation on ps3recomp"
)

# ---------------------------------------------------------------------------
# Standards
# ---------------------------------------------------------------------------
set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Prefer Ninja if available
if(NOT CMAKE_GENERATOR MATCHES "Ninja" AND NOT DEFINED ENV{CMAKE_GENERATOR})
    message(STATUS "Tip: use -G Ninja for faster builds")
endif()

# ---------------------------------------------------------------------------
# The two directories this project is built from
# ---------------------------------------------------------------------------
# PS3RECOMP_DIR is the toolkit checkout: include/, runtime/, libs/, tools/.
# RECOMP_DIR is where the lifter's output for THIS game lives. They are
# separate on purpose -- a port keeps its generated code in its own tree and
# points at whatever toolkit checkout it is building against:
#
#   cmake -B build -G Ninja \
#         -DPS3RECOMP_DIR=/path/to/ps3recomp \
#         -DRECOMP_DIR=/path/to/my_game/recompiled
#
if(NOT DEFINED PS3RECOMP_DIR)
    # Default: the ps3recomp fork checked out as this repo's submodule
    # (rigaz29/ps3recomp, branch gowa).
    get_filename_component(PS3RECOMP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/ps3recomp" ABSOLUTE)
endif()
get_filename_component(PS3RECOMP_DIR "${PS3RECOMP_DIR}" ABSOLUTE)

set(RECOMP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/recompiled" CACHE PATH
    "Directory holding the lifter's output: ppu_recomp.h and the lifted sources")
get_filename_component(RECOMP_DIR "${RECOMP_DIR}" ABSOLUTE)

message(STATUS "ps3recomp SDK:   ${PS3RECOMP_DIR}")
message(STATUS "Lifted output:   ${RECOMP_DIR}")

if(NOT EXISTS "${RECOMP_DIR}/ppu_recomp.h")
    message(FATAL_ERROR
        "No ppu_recomp.h in ${RECOMP_DIR}.\n"
        "That header and the lifted sources beside it are what "
        "tools/ppu_lifter.py writes. Run the lifter, drop its output there, "
        "or point -DRECOMP_DIR= at wherever it already is.")
endif()

# The lifted translation units. A game's lift is hundreds of generated files,
# so they are globbed rather than listed; re-run CMake after a fresh lift.
file(GLOB RECOMP_SOURCES CONFIGURE_DEPENDS
    "${RECOMP_DIR}/*.c"
    "${RECOMP_DIR}/*.cpp"
)
if(NOT RECOMP_SOURCES)
    message(FATAL_ERROR
        "${RECOMP_DIR} has a ppu_recomp.h but no .c or .cpp beside it. The "
        "lifted functions and the function table live in those; without them "
        "there is nothing to run.")
endif()
list(LENGTH RECOMP_SOURCES RECOMP_SOURCE_COUNT)
message(STATUS "Lifted sources:  ${RECOMP_SOURCE_COUNT} file(s)")

# ---------------------------------------------------------------------------
# ps3recomp runtime library
# ---------------------------------------------------------------------------
# Built from source as a subdirectory rather than imported as a prebuilt
# archive. A static library carries none of its own link requirements, so an
# imported one arrives without SDL2, pthreads, the Metal frameworks or the
# Winsock/XInput imports -- the link then fails on every platform for a
# different reason. add_subdirectory hands all of that over with the target.
# PORT_SPU_JOBCAP: SPU job capture and replay (SPU_JOB_CAPTURE, SPU_JOB_REPLAY,
# gowa.py replay). Its hooks wrap the runtime's DMA, channel and drain paths, so
# only measurement builds have them (gowa.py build --jobcap) and a default build
# compiles those paths as before. Before add_subdirectory: the runtime library
# needs the definition too.
option(PORT_SPU_JOBCAP "SPU job capture and replay hooks (measurement builds)" OFF)
get_directory_property(port_compile_defs COMPILE_DEFINITIONS)
if(PORT_SPU_JOBCAP)
    add_compile_definitions(PS3_SPU_JOBCAP)
endif()
# PORT_GAME_MODULE: the Kit release. The game's code goes into ascension_game.dll and the program is built without it
# (port/game_module.h). Off, one exe, as the Prebuilt release has it.
option(PORT_GAME_MODULE "The game's code in ascension_game.dll, the program without it (the Kit release)" OFF)
if(PORT_GAME_MODULE)
    add_compile_definitions(PS3_GAME_MODULE_HOST)
endif()
# PORT_ANR (beta): graphics.frame_generation = anr has the player's own ANR FG DLL (Apex Neural Rendering) make the
# generated frames in FSR's swap chain (docs/notes/2026-11-22-anr-fg-beta.md); ps3recomp's PS3RECOMP_ANR. Nothing of
# ANR is built in or shipped: it has no licence, and the player adds its zip in the launcher.
option(PORT_ANR "ANR frame generation, beta: graphics.frame_generation = anr" ON)
if(PORT_ANR)
    set(PS3RECOMP_ANR ON CACHE BOOL "ANR frame generation, beta: graphics.frame_generation = anr" FORCE)
endif()
# PORT_DLSS: graphics.scaling = dlss, NVIDIA DLSS Super Resolution and DLAA on RTX cards (ps3recomp's PS3RECOMP_DLSS). The
# build fetches NVIDIA's NGX headers and library into the build folder; the launcher fetches nvngx_dlss.dll for a player
# who picks it. Nothing of NVIDIA's is kept in this repository.
option(PORT_DLSS "NVIDIA DLSS Super Resolution: graphics.scaling = dlss" ON)
if(PORT_DLSS)
    set(PS3RECOMP_DLSS ON CACHE BOOL "NVIDIA DLSS Super Resolution: graphics.scaling = dlss" FORCE)
endif()
# The game has no SDATA and its one EDAT needs a key we do not have, so the build
# leaves the decryption out: no keys in the exe and nothing written beside the
# game's files.
option(PS3RECOMP_NO_DECRYPT "Build without EDAT/SDATA decryption or its keys" ON)
add_subdirectory("${PS3RECOMP_DIR}" "${CMAKE_BINARY_DIR}/ps3recomp_sdk"
                 EXCLUDE_FROM_ALL)
# The lifted SPU code takes it with its other definitions (spu_defs below); the
# lifted PPU code has none of the hooks, and with the definition on its command
# line every switch rebuilt all of it.
set_directory_properties(PROPERTIES COMPILE_DEFINITIONS "${port_compile_defs}")

# ---------------------------------------------------------------------------
# The HLE NID table
# ---------------------------------------------------------------------------
# Maps each firmware import NID onto the handler in the runtime that answers
# it. A port may keep a hand-curated one beside its lift; otherwise generate
# the canonical every-module table, which is what the toolkit's own boot
# harness uses.
if(EXISTS "${RECOMP_DIR}/ppu_hle_nids.cpp")
    set(HLE_NID_TABLE "${RECOMP_DIR}/ppu_hle_nids.cpp")
    message(STATUS "HLE NID table:   ${HLE_NID_TABLE}")
else()
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    set(HLE_NID_TABLE "${CMAKE_CURRENT_BINARY_DIR}/ppu_hle_nids.cpp")
    # The generator discovers handlers from library definitions. Rebuild when
    # an existing module changes, and reconfigure when a new module is added.
    file(GLOB_RECURSE HLE_NID_SOURCES CONFIGURE_DEPENDS
        "${PS3RECOMP_DIR}/libs/*.c")
    # A removed input cannot make the output older than a remaining dependency.
    # Track the list itself so deletions also remove stale handler references.
    set(HLE_NID_SOURCE_LIST "${CMAKE_CURRENT_BINARY_DIR}/hle_nid_sources.txt")
    file(GENERATE OUTPUT "${HLE_NID_SOURCE_LIST}" CONTENT "${HLE_NID_SOURCES}\n")
    # cellAtrac stays out: the game does not import it, and a handler in the table
    # would link its LGPL decoder into the exe.
    add_custom_command(
        OUTPUT "${HLE_NID_TABLE}"
        COMMAND "${Python3_EXECUTABLE}"
                "${PS3RECOMP_DIR}/tools/gen_hle_nids.py"
                --out "${HLE_NID_TABLE}" --all --skip cellAtrac
        DEPENDS "${PS3RECOMP_DIR}/tools/gen_hle_nids.py"
                "${PS3RECOMP_DIR}/tools/nid_database.py"
                ${HLE_NID_SOURCES} "${HLE_NID_SOURCE_LIST}"
        COMMENT "Generating the HLE NID -> handler table")
    message(STATUS "HLE NID table:   generated (every module)")
endif()

# ---------------------------------------------------------------------------
# The game executable
# ---------------------------------------------------------------------------
# The PPU boot scaffold is compiled here rather than taken from the runtime
# library: every one of these files #includes the lifter's per-game
# ppu_recomp.h, so they can only be built against a particular lift.
set(PS3RECOMP_SCAFFOLD
    "${PS3RECOMP_DIR}/runtime/ppu/ppu_loader.cpp"
    "${PS3RECOMP_DIR}/runtime/ppu/ppu_hle.cpp"
    "${PS3RECOMP_DIR}/runtime/ppu/ppu_fs.cpp"
    "${PS3RECOMP_DIR}/runtime/ppu/ppu_sysprx.cpp"
)
if(PS3RECOMP_NO_DECRYPT)
    set_source_files_properties("${PS3RECOMP_DIR}/runtime/ppu/ppu_fs.cpp" PROPERTIES
                                COMPILE_DEFINITIONS PS3RECOMP_NO_DECRYPT)
endif()

# ---------------------------------------------------------------------------
# Lifted SPU images (optional)
# ---------------------------------------------------------------------------
# A title that runs SPU work gets its images lifted into <SPU_DIR>/<image>/ by
# tools/spu_lifter.py, with a registration TU generated by
# tools/build_spu_workloads.py. cellSpurs dispatches them by content
# fingerprint, so the generated table is keyed to the images THIS build ships:
# a table generated from another release registers signatures that can never
# match, which is worse than shipping none. Both the table and the job-module
# registry self-register from constructors and are therefore optional -- a tree
# that has not lifted its SPU images yet configures and links without them.
set(SPU_DIR "${CMAKE_CURRENT_SOURCE_DIR}/spu" CACHE PATH
    "Directory holding the lifted SPU images (<SPU_DIR>/<image>/spu_recomp.c)")
option(PORT_ENABLE_SPU "Compile and register the title's lifted SPU images" ON)

set(PORT_SPU_INPUTS "" CACHE STRING
    "Input files to scan for all embedded SPU ELF programs (semicolon-separated decrypted ELF/PRX/data paths)")
set(SPU_SOURCES "")
# SPU loops that span many small chunks: lifted one function per chunk, every
# branch between them is a trampoline round trip. Merging them was worth a fifth
# of a particle task's time in the God of War HD port.
option(PORT_SPU_MERGE_CHUNKS "Lift the embedded SPU programs with --merge-chunks" ON)
# The title patches' edits of the embedded SPU programs (scripts/title_patches.json, "image" edits), written by
# gowa.py: each lifted both ways behind its patch's guard.
set(PORT_SPU_INSN_PATCHES "" CACHE STRING "JSON of instruction edits of the embedded SPU programs (build_spu_workloads.py --insn-patches)")
if(PORT_ENABLE_SPU AND PORT_SPU_INPUTS)
    include("${PS3RECOMP_DIR}/cmake/PS3RecompSPU.cmake")
    set(PS3RECOMP_SPU_MERGE_CHUNKS ${PORT_SPU_MERGE_CHUNKS})
    set(PS3RECOMP_SPU_INSN_PATCHES "${PORT_SPU_INSN_PATCHES}")
    ps3recomp_generate_spu("${CMAKE_CURRENT_BINARY_DIR}/generated_spu" ${PORT_SPU_INPUTS})
    list(APPEND SPU_SOURCES ${SPU_GENERATED_SOURCES}
         "${PS3RECOMP_DIR}/runtime/spu/spu_dispatch_mt.c")
elseif(PORT_ENABLE_SPU)
    file(GLOB SPU_LIFTED CONFIGURE_DEPENDS "${SPU_DIR}/*/spu_recomp.c")
    if(SPU_LIFTED)
        list(LENGTH SPU_LIFTED SPU_IMAGE_COUNT)
        message(STATUS "Lifted SPU:      ${SPU_IMAGE_COUNT} image(s)")
        # The musttail indirect-branch fast path. Excluded from the runtime
        # library on purpose (see the SDK root CMakeLists): it must be built
        # here, by clang, or the tail call degrades to a plain call and a guest
        # loop that branches indirectly walks the thread stack off its guard
        # page a few thousand iterations in.
        list(APPEND SPU_SOURCES ${SPU_LIFTED}
             "${PS3RECOMP_DIR}/runtime/spu/spu_dispatch_mt.c")
        # Generated beside the lift; each is present only once its generator
        # has been run, so each is included only if it is actually here.
        foreach(gen IN ITEMS spu_workloads.c jobmods_register.c taskset_policy_bytes.c)
            if(EXISTS "${SPU_DIR}/${gen}")
                list(APPEND SPU_SOURCES "${SPU_DIR}/${gen}")
            else()
                message(STATUS "  (no ${gen} -- not registered)")
            endif()
        endforeach()
    else()
        message(STATUS "Lifted SPU:      none found in ${SPU_DIR}")
    endif()
endif()

# The Wws_Job policy module (the title's SPURS job workloads), a raw SPU image
# in the game ELF that `scripts/gowa.py lift` lifts into spu/wwspm/. It builds
# with the other lifted SPU sources.
file(GLOB WWS_PM_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/spu/wwspm/*.c")
if(WWS_PM_SOURCES)
    message(STATUS "Wws_Job PM:      lifted")
    list(APPEND SPU_SOURCES ${WWS_PM_SOURCES})
endif()

# The WWS job modules the title links into its own ELF, which the policy module
# streams into local store from fixed addresses. `scripts/gowa.py lift` lifts
# them (tools/lift_jobmods.py --engine-elf) into spu/jobmods/, and each
# registers as a verified region at its address, so a job runs lifted rather
# than in the SPU interpreter.
file(GLOB JOBMOD_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/spu/jobmods/*/spu_recomp.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/spu/jobmods/jobmods_register.c")
if(JOBMOD_SOURCES)
    message(STATUS "WWS job modules: lifted")
    list(APPEND SPU_SOURCES ${JOBMOD_SOURCES})
endif()

# The position-independent code pieces the EDGE jobs stream to wherever they
# have room (tools/lift_spu_pic.py, from scripts/spu_pic_pieces.json): each
# registers as a position-independent verified region and runs lifted at
# whatever address it lands.
file(GLOB PIC_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/spu/picfrags/*/spu_recomp.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/spu/picfrags/pic_register.c")
if(PIC_SOURCES)
    message(STATUS "SPU PIC pieces:  lifted")
    list(APPEND SPU_SOURCES ${PIC_SOURCES})
endif()

# Native code that lifted SPU functions call at their entry (scripts/
# spu_native_hooks.json; `gowa.py lift` puts the calls in). Built as lifted SPU
# code is, with the same float mode and instruction set.
# A new or removed file here makes the next build configure again, in the
# environment of whatever runs it. Build through `gowa.py build` then (with
# GOWA_BUILD_DIR for another tree): a bare `cmake --build` from a shell without
# clang-cl and the MSVC tools fails the compiler check, and CMake then drops the
# cache and CMakeFiles, every object with them.
if(JOBMOD_SOURCES)
    file(GLOB NATIVE_SPU_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/native/spu_*.c")
    list(APPEND SPU_SOURCES ${NATIVE_SPU_SOURCES})
endif()

if(PORT_GAME_MODULE)
    # Nothing calls it (the lifted code goes through spu_indirect_branch), so neither side builds it.
    list(REMOVE_ITEM SPU_SOURCES "${PS3RECOMP_DIR}/runtime/spu/spu_dispatch_mt.c")
    add_library(ascension_game SHARED port/game_module.c ${RECOMP_SOURCES} ${SPU_SOURCES})
    set(PORT_GAME_SOURCES port/game_module_host.c)
else()
    set(PORT_GAME_SOURCES ${RECOMP_SOURCES} ${SPU_SOURCES})
endif()

add_executable(${PROJECT_NAME}
    port/cpu_check.c
    port/lfqueue.cpp
    port/main.cpp
    port/launcher.cpp
    port/i18n.cpp
    port/update_check.cpp
    port/anr_get.cpp
    port/dlss_get.cpp
    port/update_feed.cpp
    port/report.cpp
    port/game_find.cpp
    port/game_prepare.cpp
    port/portable_copy.cpp
    port/stubs.cpp
    port/poll_wait.cpp
    port/cheats.cpp
    port/trophies.cpp
    port/vram_guard.cpp
    port/sound_fix.cpp
    port/level_unload.cpp
    port/boot_screens.cpp
    port/patches.cpp
    port/ultrawide.cpp
    port/photo_camera.cpp
    port/camera_shake.cpp
    port/cloth.cpp
    port/hud.cpp
    port/god_rays.cpp
    port/game_menu.cpp
    port/online.cpp
    port/multiplayer.cpp
    port/precompile.cpp
    port/loading_screen.cpp
    port/precompile_music.cpp
    port/mods.cpp
    port/textures.cpp
    port/whole_textures.cpp
    port/button_icons.cpp
    port/edge_prop.c
    port/skel_prop.c
    ${PS3RECOMP_SCAFFOLD}
    ${HLE_NID_TABLE}
    ${PORT_GAME_SOURCES}
)

# The commits this build came from, for the log and the problem report. Only on report.cpp: on the
# whole target each commit would rebuild everything. `gowa.py build` configures every time.
find_package(Git QUIET)
set(GOWA_PORT_COMMIT "unknown")
set(GOWA_FORK_COMMIT "unknown")
if(GIT_FOUND)
    execute_process(COMMAND "${GIT_EXECUTABLE}" describe --always --dirty --abbrev=8
                    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" RESULT_VARIABLE _git_rc
                    OUTPUT_VARIABLE _git_out OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    if(_git_rc EQUAL 0 AND _git_out)
        set(GOWA_PORT_COMMIT "${_git_out}")
    endif()
    execute_process(COMMAND "${GIT_EXECUTABLE}" describe --always --dirty --abbrev=8
                    WORKING_DIRECTORY "${PS3RECOMP_DIR}" RESULT_VARIABLE _git_rc
                    OUTPUT_VARIABLE _git_out OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    if(_git_rc EQUAL 0 AND _git_out)
        set(GOWA_FORK_COMMIT "${_git_out}")
    endif()
endif()
set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/port/report.cpp" PROPERTIES COMPILE_DEFINITIONS
    "GOWA_PORT_COMMIT=\"${GOWA_PORT_COMMIT}\";GOWA_FORK_COMMIT=\"${GOWA_FORK_COMMIT}\"")

# zlib 1.3.1's inflate (zlib license, third_party/zlib), for precompile.cpp to read
# the game's PSARC archives. Its own flags only: nothing goes target-wide (see the
# SPU sources below).
set(ZLIB_INFLATE_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/zlib/adler32.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/zlib/crc32.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/zlib/inffast.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/zlib/inflate.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/zlib/inftrees.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/zlib/zutil.c")
set_source_files_properties(${ZLIB_INFLATE_SOURCES} PROPERTIES COMPILE_OPTIONS "-O2;-w")
target_sources(${PROJECT_NAME} PRIVATE ${ZLIB_INFLATE_SOURCES})

# The lifted SPU sources use bare #include "spu_context.h". Scope that include
# directory (and their flags) to those TUs alone: adding it to the whole target
# changes the compile command of every lifted PPU TU, and those are large enough
# that the needless rebuild is measured in tens of minutes.
#   SPU_USE_DISPATCH_MT -- route SPU_IB_DISPATCH through the musttail path.
#   -O2                 -- the target-wide -O1 exists for the huge PPU TUs; the
#                          SPU sources are small and decode-hot, so they get
#                          full optimization. The last -O on the line wins.
#   -msse4.1 / -mavx2   -- the SPU helpers pick their SIMD forms at compile time:
#                          pshufb for shufb (SSE4.1), f64x4 for fa/fm/fma (AVX2).
#                          Built for baseline x86-64, shufb was a byte loop and
#                          the float ops ran lane by lane: 55% and 25% of an
#                          audio mixer's SPU time in the God of War HD port.
#                          PORT_AVX2=OFF builds the same sources for CPUs with AVX
#                          and without AVX2 and FMA3: port/kit/avx_only.h, forced
#                          in first, stands in for what they do not have.
#   /GS-                -- no stack cookie in lifted SPU functions (below).
#   -mfma               -- with AVX2 (every AVX2 CPU has FMA3): SPU_FLOAT_RZ's fma is
#                          one vfmadd. -ffp-contract=off keeps clang from fusing
#                          anything else, as built without FMA3 it could not.
#   PORT_SPU_LINES      -- line tables for the lifted SPU code and a PDB, so a
#                          PS3_SAMPLE_THREAD profile names the lifted C line,
#                          i.e. the SPU instruction, each sample landed on
#                          (gowa.py symbolize --lines). Line tables do not
#                          change the generated code; the link keeps /OPT:REF
#                          and /OPT:ICF, which /DEBUG would otherwise drop.
#   PORT_SPU_FLOAT_RZ_ONLY -- the lifted SPU code carries only the
#                          round-toward-zero forms of single precision
#                          (SPU_FLOAT_RZ_ONLY), and the port always runs SPU code
#                          in that mode. Chosen at run time, every float operation
#                          was compiled in both forms -- the exact one widened to
#                          double beside the native one -- about two and a half
#                          times the code of a float-heavy job, for the same
#                          results.
#   PORT_SPU_FLOAT_APPROX -- with PORT_SPU_FLOAT_RZ_ONLY: a zero result of an SPU
#                          float operation keeps the host's sign, -0 where the SPU
#                          has +0 (SPU_FLOAT_APPROX), which saves the two
#                          operations that make it +0. The extended-range checks
#                          stay: this title's EDGE jobs depend on them. Off, the
#                          lifted SPU code is bit-exact.
#   PORT_SPU_RESTRICT   -- the lifted SPU functions take their context as
#                          __restrict (SPU_RESTRICT): a local-store store no
#                          longer makes the compiler reload guest registers, or
#                          the local-store pointer, from the context. Only the
#                          context pointer reaches the context while lifted code
#                          runs (the runtime's thread-local context pointers are
#                          compared, never read through).
#   PORT_SPU_LS_DIAG    -- the local-store diagnostics (SPU_LS_WATCH,
#                          SPU_LS_LOWREAD, SPU_SMC_WATCH, SPU_WWS_PROBE) see the
#                          lifted SPU code's quadword loads and stores. Off
#                          (SPU_LS_NO_DIAG), those have no gate: a load and a
#                          branch less at every lqd/stqd.
option(PORT_AVX2 "The game's code for CPUs with AVX2 and FMA3; OFF: for CPUs with AVX alone (clang)" ON)
if(NOT PORT_AVX2)
    set_property(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/port/cpu_check.c" APPEND PROPERTY COMPILE_DEFINITIONS PORT_AVX_ONLY)
endif()
if(MSVC)
    set(avx_only_opts -mavx "/FI${CMAKE_CURRENT_SOURCE_DIR}/port/kit/avx_only.h")
else()
    set(avx_only_opts -mavx -include "${CMAKE_CURRENT_SOURCE_DIR}/port/kit/avx_only.h")
endif()
option(PORT_SPU_LINES "Line tables for the lifted SPU code, and a PDB (profiling)" OFF)
# PORT_RT_LINES: line tables for the runtime library and a PDB, the lifted code as it is, so a PS3_SAMPLE_THREAD
# profile names the runtime's lines (llvm-symbolizer on the samples' RVAs) without building the lifted code again.
# Line tables do not change the generated code. gowa.py build -D PORT_RT_LINES=ON.
option(PORT_RT_LINES "Line tables for the runtime library, and a PDB (profiling)" OFF)
option(PORT_SPU_FLOAT_RZ_ONLY "Lifted SPU code with the round-toward-zero float forms only" ON)
option(PORT_SPU_FLOAT_APPROX "Lifted SPU code: a zero float result may be -0 (SPU_FLOAT_APPROX)" OFF)
option(PORT_SPU_LS_DIAG "Local-store diagnostics in the lifted SPU code (a gate per lqd/stqd)" OFF)
option(PORT_SPU_RESTRICT "Lifted SPU functions take their context as __restrict" OFF)
# PORT_SPU_PGO: profile-guided optimization of the lifted SPU code (clang).
#   gen          -- instrument it; main.cpp writes the profile to LLVM_PROFILE_FILE every 15 s
#   <.profdata>  -- optimize it with that profile (llvm-profdata merge of the runs')
set(PORT_SPU_PGO "" CACHE STRING "Lifted SPU code: 'gen' to instrument, or a .profdata to use")
# PORT_PPU_PGO: the same for the lifted PPU code.
set(PORT_PPU_PGO "" CACHE STRING "Lifted PPU code: 'gen' to instrument, or a .profdata to use")
if(SPU_SOURCES)
    # SPU_INLINE_MFC_PARAMS: the MFC command parameters as stores, no call.
    set(spu_defs SPU_USE_DISPATCH_MT SPU_INLINE_MFC_PARAMS)
    if(PORT_GAME_MODULE)
        list(APPEND spu_defs PS3_GAME_MODULE)
    endif()
    if(PORT_SPU_JOBCAP)
        list(APPEND spu_defs PS3_SPU_JOBCAP)
    endif()
    if(NOT PORT_SPU_LS_DIAG)
        list(APPEND spu_defs SPU_LS_NO_DIAG)
    endif()
    if(PORT_SPU_RESTRICT)
        list(APPEND spu_defs SPU_RESTRICT=__restrict)
    endif()
    if(PORT_SPU_FLOAT_RZ_ONLY)
        list(APPEND spu_defs SPU_FLOAT_RZ_ONLY)
        if(PORT_SPU_FLOAT_APPROX)
            list(APPEND spu_defs SPU_FLOAT_APPROX)
        endif()
        # main.cpp then sets SPU_FLOAT_RZ=1 whatever the environment says.
        set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/port/main.cpp" PROPERTIES
            COMPILE_DEFINITIONS PORT_SPU_FLOAT_RZ_ONLY)
    endif()
    set_source_files_properties(${SPU_SOURCES} PROPERTIES
        INCLUDE_DIRECTORIES "${PS3RECOMP_DIR}/runtime/spu"
        COMPILE_DEFINITIONS "${spu_defs}")
    if(NOT MSVC OR CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        set(spu_opts -O2 -msse4.1)
        if(PORT_AVX2)
            list(APPEND spu_opts -mavx2 -mfma -ffp-contract=off)
        else()
            list(APPEND spu_opts ${avx_only_opts} -DAVX_ONLY_TOWARD_ZERO -ffp-contract=off)
        endif()
        if(PORT_SPU_LINES)
            list(APPEND spu_opts -gline-tables-only)
        endif()
        # No stack cookie: every lifted function with a large frame set and
        # checked one at each entry and exit, and a transfer between lifted
        # functions is an exit and an entry. The frames hold guest register
        # values, not host buffers.
        if(MSVC)
            list(APPEND spu_opts /GS-)
        else()
            list(APPEND spu_opts -fno-stack-protector)
        endif()
        if(PORT_SPU_PGO STREQUAL "gen")
            list(APPEND spu_opts -fprofile-instr-generate)
        elseif(PORT_SPU_PGO)
            list(APPEND spu_opts "-fprofile-instr-use=${PORT_SPU_PGO}" -Wno-profile-instr-unprofiled
                 -Wno-profile-instr-out-of-date -Wno-profile-instr-missing)
        endif()
        set_source_files_properties(${SPU_SOURCES} PROPERTIES COMPILE_OPTIONS "${spu_opts}")
    endif()
    if((PORT_SPU_LINES OR PORT_RT_LINES) AND MSVC)
        target_link_options(${PROJECT_NAME} PRIVATE /DEBUG /OPT:REF /OPT:ICF)
    endif()
    if(PORT_RT_LINES)
        target_compile_options(ps3recomp_runtime PRIVATE -gline-tables-only)
    endif()
    if(PORT_SPU_PGO STREQUAL "gen" OR PORT_PPU_PGO STREQUAL "gen")
        # The profile runtime of the clang that builds the port, next to its linker.
        get_filename_component(_llvm_bin "${CMAKE_LINKER}" DIRECTORY)
        file(GLOB _pgo_rt "${_llvm_bin}/../lib/clang/*/lib/windows/clang_rt.profile-x86_64.lib")
        if(NOT _pgo_rt)
            message(FATAL_ERROR "PORT_SPU_PGO=gen: no clang_rt.profile-x86_64.lib near ${CMAKE_LINKER}")
        endif()
        list(GET _pgo_rt 0 _pgo_rt)
        target_link_libraries(${PROJECT_NAME} PRIVATE "${_pgo_rt}")
        set_property(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/port/main.cpp" APPEND PROPERTY
                     COMPILE_DEFINITIONS PORT_SPU_PGO_GEN)
    endif()
endif()

# app.rc carries the version block and the manifest, and needs a
# resource compiler. Listing it as a source on a host that has none is not a
# link error, it is a "no rule to make" for a file nothing can consume.
if(WIN32 AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/port/app.rc")
    target_sources(${PROJECT_NAME} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/port/app.rc")
    set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/port/app.rc" PROPERTIES
                                OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/port/gowa.manifest;${CMAKE_CURRENT_SOURCE_DIR}/port/version.h;${CMAKE_CURRENT_SOURCE_DIR}/port/app.ico;${CMAKE_CURRENT_SOURCE_DIR}/third_party/silkscreen/Silkscreen-Regular.ttf;${CMAKE_CURRENT_SOURCE_DIR}/third_party/silkscreen/Silkscreen-Bold.ttf;${CMAKE_CURRENT_SOURCE_DIR}/port/lang/id.po;${CMAKE_CURRENT_SOURCE_DIR}/port/lang/zh-s.po;${CMAKE_CURRENT_SOURCE_DIR}/port/lang/zh-t.po;${CMAKE_CURRENT_SOURCE_DIR}/port/lang/ru.po;${CMAKE_CURRENT_SOURCE_DIR}/port/lang/es.po;${CMAKE_CURRENT_SOURCE_DIR}/port/lang/pt-br.po;${CMAKE_CURRENT_SOURCE_DIR}/port/lang/de.po")
    # The manifest comes from app.rc; the linker's own would be a second one.
    if(MSVC)
        target_link_options(${PROJECT_NAME} PRIVATE "/MANIFEST:NO")
    endif()
endif()

target_include_directories(${PROJECT_NAME} PRIVATE
    "${RECOMP_DIR}"                            # the generated ppu_recomp.h
    "${PS3RECOMP_DIR}"
    "${PS3RECOMP_DIR}/include"
    "${PS3RECOMP_DIR}/runtime/ppu"
    "${PS3RECOMP_DIR}/runtime/spu"
    "${PS3RECOMP_DIR}/runtime/memory"
    "${PS3RECOMP_DIR}/runtime/syscalls"
    "${PS3RECOMP_DIR}/runtime/platform"        # win32_compat.h and friends
    "${PS3RECOMP_DIR}/libs/video"
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(${PROJECT_NAME} PRIVATE
    ps3recomp_runtime
)

# The runtime is C++, and on Apple also Objective-C. Letting CMake infer the
# link language from the generated C would leave the C++ standard library out.
# What a player sees. The target keeps its name, so the objects' paths do not change.
set(PORT_EXE_NAME "Ascension-R")
set_target_properties(${PROJECT_NAME} PROPERTIES LINKER_LANGUAGE CXX OUTPUT_NAME "${PORT_EXE_NAME}")
if(MSVC)
    target_link_options(${PROJECT_NAME} PRIVATE /ENTRY:gowa_entry)   # cpu_check.c
endif()

# Windows system import libraries. dbghelp symbolizes crash-handler addresses
# against the PDB, user32 and gdi32 are what the backend's window and its GDI
# present are made of, imm32 is where an input method writes, and winmm is timeBeginPeriod. None of the five names
# anything a POSIX linker can find; the D3D12 backend's own imports come in
# through the #pragma comment(lib) in libs/video/rsx_d3d12_backend.c.
if(WIN32)
    target_link_libraries(${PROJECT_NAME} PRIVATE
        dbghelp
        user32
        gdi32
        imm32
        winmm
    )
    # A linker map, so the PS3_SAMPLE profiler's raw RVAs in runtime code can be
    # named (tools: scripts/gowa.py symbolize). Costs nothing at run time.
    if(MSVC)
        target_link_options(${PROJECT_NAME} PRIVATE "/MAP:${CMAKE_BINARY_DIR}/${PORT_EXE_NAME}.map")
    endif()
endif()

# ---------------------------------------------------------------------------
# Compiler-specific flags
# ---------------------------------------------------------------------------
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(${PROJECT_NAME} PRIVATE
        -Wall -Wextra -Wno-unused-parameter
        -fno-strict-aliasing
        # The lift spells PPC arithmetic as signed C arithmetic, which must wrap;
        # without this, clang exploits overflow UB (e.g. folds "x*x < 0" to false).
        -fwrapv
    )
    # An executable's thread-locals are set up as each thread starts. The on-demand guard is for a
    # DLL that loads later, and it costs a load and a branch at every access.
    if(MSVC)
        target_compile_options(${PROJECT_NAME} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/Zc:tlsGuards->)
    endif()
elseif(MSVC)
    target_compile_options(${PROJECT_NAME} PRIVATE
        /W3 /wd4100 /wd4244 /wd4267
        /Zc:__cplusplus         # report correct __cplusplus value
        # ppu_recomp.h defines PPU_FENCE, the lowering of the guest's
        # sync/lwsync/eieio/isync, and in C that is <stdatomic.h>. The lifter
        # writes C++ by default, but --single-file writes ppu_recomp.c, and a
        # port that took it would not compile without this. The runtime's own
        # build already carries the same flag for the same reason.
        /experimental:c11atomics
    )
    target_compile_definitions(${PROJECT_NAME} PRIVATE
        _CRT_SECURE_NO_WARNINGS
    )
endif()

# The lifted translation units are machine-generated and can run to hundreds of
# thousands of lines each, so they get their own flags:
#
#   - warnings off. They are about generated code and nobody will act on them,
#     and at this volume they bury the diagnostics that matter.
#   - no floating-point contraction. arm64 fuses a multiply and an add by
#     default; a PPC fmadd is spelt as one where the lifter means one.
#   - /bigobj on MSVC. A single lifted file routinely passes the 65,536-section
#     limit of the default object format.
#   - FMA3 on x86-64 (PORT_AVX2, on by default). PPC fmadd/fmsub are lifted
#     as fma(), and built for baseline x86-64 each one is a call into the CRT's
#     software fma: 176 of them in one lifted file. -mfma makes each a vfmadd,
#     with the same correctly rounded result. OFF: port/kit/avx_only.h's fma.
set(recomp_fma OFF)
if(PORT_AVX2 AND CMAKE_SYSTEM_PROCESSOR MATCHES "AMD64|x86_64")
    set(recomp_fma ON)
endif()
if(MSVC)
    set(recomp_opts /w /bigobj)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        list(APPEND recomp_opts /clang:-ffp-contract=off)
        if(recomp_fma)
            list(APPEND recomp_opts /clang:-mfma)
        elseif(NOT PORT_AVX2)
            list(APPEND recomp_opts ${avx_only_opts})
        endif()
    endif()
else()
    set(recomp_opts -w -ffp-contract=off)
    if(recomp_fma)
        list(APPEND recomp_opts -mfma)
    elseif(NOT PORT_AVX2)
        list(APPEND recomp_opts ${avx_only_opts})
    endif()
endif()
if(PORT_PPU_PGO STREQUAL "gen")
    list(APPEND recomp_opts -fprofile-instr-generate)
elseif(PORT_PPU_PGO)
    list(APPEND recomp_opts "-fprofile-instr-use=${PORT_PPU_PGO}")
endif()
# PORT_PPU_RESTRICT: the lifted PPU functions take their context as __restrict (ppu_recomp.h).
option(PORT_PPU_RESTRICT "Lifted PPU functions take their context as __restrict" OFF)
if(PORT_PPU_RESTRICT)
    list(APPEND recomp_opts /clang:-mllvm /clang:-capture-tracking-max-uses-to-explore=1000000)
endif()
set_source_files_properties(${RECOMP_SOURCES} PROPERTIES
    COMPILE_OPTIONS "${recomp_opts}")

# PPC float arithmetic without the NaN checks (PORT_PPU_FAST_FP): the lifted game
# code takes the host's NaN, which differs from the PPC one only in its sign and
# in which of two NaN operands propagates. It made hot float code markedly
# shorter in the God of War HD port, whose frames looked the same either way.
# Off until this title boots and can be compared with it on.
option(PORT_PPU_FAST_FP "Lifted game code: host NaN results instead of the PPC ones" OFF)
if(PORT_PPU_FAST_FP)
    set_property(SOURCE ${RECOMP_SOURCES} APPEND PROPERTY COMPILE_DEFINITIONS PPU_FAST_FP)
endif()

# The lifted code's memory helpers without their per-function arithmetic, the store watches and the
# alignment branches, and its tail calls through the context (ppu_recomp.h). main.cpp calls
# ppu_mm_fix before the guest runs.
option(PORT_PPU_MM_LEAN "Lifted game code: the lean memory helpers" ON)
if(PORT_PPU_MM_LEAN)
    set_property(SOURCE ${RECOMP_SOURCES} APPEND PROPERTY COMPILE_DEFINITIONS PPU_MM_LEAN)
endif()
if(PORT_PPU_RESTRICT)
    set_property(SOURCE ${RECOMP_SOURCES} APPEND PROPERTY COMPILE_DEFINITIONS PPU_CTX_RESTRICT)
endif()

# The game's DLL takes the exe's flags and links against nothing: everything it calls comes through port/game_module.c.
if(PORT_GAME_MODULE)
    target_include_directories(ascension_game PRIVATE $<TARGET_PROPERTY:${PROJECT_NAME},INCLUDE_DIRECTORIES>)
    target_compile_options(ascension_game PRIVATE $<TARGET_PROPERTY:${PROJECT_NAME},COMPILE_OPTIONS> /GS-)
    set_target_properties(ascension_game PROPERTIES LINKER_LANGUAGE CXX)
    target_link_options(ascension_game PRIVATE /NODEFAULTLIB /NOENTRY /MANIFEST:NO "/MAP:${CMAKE_BINARY_DIR}/ascension_game.map")
    set_property(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/port/main.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/port/launcher.cpp"
                 "${CMAKE_CURRENT_SOURCE_DIR}/port/report.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/port/precompile.cpp"
                 "${CMAKE_CURRENT_SOURCE_DIR}/port/cpu_check.c"
                 APPEND PROPERTY COMPILE_DEFINITIONS PORT_GAME_MODULE)
endif()

# ---------------------------------------------------------------------------
# Install
# ---------------------------------------------------------------------------
install(TARGETS ${PROJECT_NAME} RUNTIME DESTINATION bin)
