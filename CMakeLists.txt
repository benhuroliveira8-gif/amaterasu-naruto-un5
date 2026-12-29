cmake_minimum_required(VERSION 3.20)
project(ps2-web-recomp CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(PS2_GENERATED "" CACHE PATH "Folder with the C++ generated for a game")

if(EMSCRIPTEN)
    add_compile_options(-msimd128 -mtail-call -fwasm-exceptions -sWASM_LEGACY_EXCEPTIONS=0 -pthread)
    add_link_options(-msimd128 -mtail-call -fwasm-exceptions -sWASM_LEGACY_EXCEPTIONS=0 -pthread)
endif()

if(NOT EMSCRIPTEN)
    add_executable(eerecomp
        recomp/main.cpp
        recomp/r5900.cpp
        recomp/elf.cpp
        recomp/analysis.cpp
        recomp/codegen.cpp
        recomp/snr2.cpp)
    target_compile_options(eerecomp PRIVATE -Wall -Wextra)

    add_executable(eetemplates recomp/templates.cpp)
    target_compile_options(eetemplates PRIVATE -Wall -Wextra)

    find_package(ZLIB)
    if(ZLIB_FOUND)
        add_executable(mgs_stages recomp/mgs_stages.cpp)
        target_link_libraries(mgs_stages PRIVATE ZLIB::ZLIB)
    endif()

    add_executable(vujit_dump recomp/vujit_dump.cpp runtime/src/vu_jit.cpp)
    target_include_directories(vujit_dump PRIVATE runtime/include runtime/src)
    add_executable(vurecomp recomp/vurecomp.cpp)
    target_include_directories(vurecomp PRIVATE runtime/include)
    target_compile_options(vurecomp PRIVATE -Wall -Wextra)
endif()

add_library(ps2runtime STATIC
    runtime/src/memory.cpp
    runtime/src/dispatch.cpp
    runtime/src/interp.cpp
    recomp/r5900.cpp
    runtime/src/system.cpp
    runtime/src/kernel.cpp
    runtime/src/hw.cpp
    runtime/src/cop.cpp
    runtime/src/disc.cpp
    runtime/src/dmac.cpp
    runtime/src/vif.cpp
    runtime/src/vu_micro.cpp
    runtime/src/vu_jit.cpp
    runtime/src/vu_jit_web.cpp
    runtime/src/ipu/ipu.cpp
    runtime/src/gs/gs.cpp
    runtime/src/gs/gif.cpp
    runtime/src/gs/queue.cpp
    runtime/src/gs/raster.cpp
    runtime/src/pn_traducao.cpp
    runtime/src/pn_salvar.cpp
    runtime/src/pn_estado.cpp
    runtime/src/pn_arco.cpp
    runtime/src/pn_clima.cpp
    runtime/src/pn_modelo.cpp
    runtime/src/pn_roupa.cpp
    runtime/src/iop/cpu.cpp
    runtime/src/iop/kernel.cpp
    runtime/src/iop/libs.cpp
    runtime/src/iop/hw.cpp
    runtime/src/iop/spu2.cpp
    runtime/src/iop/sio2.cpp
    runtime/src/iop/io.cpp
    runtime/src/iop/cdvd.cpp
    runtime/src/iop/sif.cpp
    runtime/src/iop/cdvdfsv.cpp)
target_include_directories(ps2runtime PUBLIC runtime/include)
target_include_directories(ps2runtime PRIVATE recomp)
target_compile_options(ps2runtime PRIVATE -Wall -Wextra)

set(PS2_WGPU_DIR "${CMAKE_SOURCE_DIR}/third_party/wgpu-native" CACHE PATH "wgpu-native release folder")
if(EMSCRIPTEN OR EXISTS "${PS2_WGPU_DIR}/lib/libwgpu_native.a")
    set(PS2_GS_WGSL "${CMAKE_BINARY_DIR}/gs_wgsl.cpp")
    add_custom_command(OUTPUT "${PS2_GS_WGSL}"
        COMMAND ${CMAKE_COMMAND} -DSRC=${CMAKE_SOURCE_DIR}/runtime/src/gs/gpu/gs.wgsl -DOUT=${PS2_GS_WGSL} -DNAME=kGsShader -P ${CMAKE_SOURCE_DIR}/cmake/embed.cmake
        DEPENDS runtime/src/gs/gpu/gs.wgsl cmake/embed.cmake)
    set(PS2_BLIT_WGSL "${CMAKE_BINARY_DIR}/blit_wgsl.cpp")
    add_custom_command(OUTPUT "${PS2_BLIT_WGSL}"
        COMMAND ${CMAKE_COMMAND} -DSRC=${CMAKE_SOURCE_DIR}/runtime/src/gs/gpu/blit.wgsl -DOUT=${PS2_BLIT_WGSL} -DNAME=kBlitShader -P ${CMAKE_SOURCE_DIR}/cmake/embed.cmake
        DEPENDS runtime/src/gs/gpu/blit.wgsl cmake/embed.cmake)
    set(PS2_SMAA_WGSL "${CMAKE_BINARY_DIR}/smaa_wgsl.cpp")
    add_custom_command(OUTPUT "${PS2_SMAA_WGSL}"
        COMMAND ${CMAKE_COMMAND} -DSRC=${CMAKE_SOURCE_DIR}/runtime/src/gs/gpu/smaa.wgsl -DOUT=${PS2_SMAA_WGSL} -DNAME=kSmaaShader -P ${CMAKE_SOURCE_DIR}/cmake/embed.cmake
        DEPENDS runtime/src/gs/gpu/smaa.wgsl cmake/embed.cmake)
    set(PS2_FRAMES_WGSL "${CMAKE_BINARY_DIR}/quadros_wgsl.cpp")
    add_custom_command(OUTPUT "${PS2_FRAMES_WGSL}"
        COMMAND ${CMAKE_COMMAND} -DSRC=${CMAKE_SOURCE_DIR}/runtime/src/gs/gpu/quadros.wgsl -DOUT=${PS2_FRAMES_WGSL} -DNAME=kFramesShader -P ${CMAKE_SOURCE_DIR}/cmake/embed.cmake
        DEPENDS runtime/src/gs/gpu/quadros.wgsl cmake/embed.cmake)
    target_include_directories(ps2runtime PRIVATE third_party/smaa)
    target_sources(ps2runtime PRIVATE runtime/src/gs/gpu/gpu.cpp runtime/src/gs/gpu/pn_smaa.cpp runtime/src/gs/gpu/pn_quadros.cpp runtime/src/gs/gpu/pn_texdump.cpp runtime/src/gs/pn_texhash.cpp runtime/src/gs/pn_hud.cpp runtime/src/gs/pn_botoes.cpp "${PS2_GS_WGSL}" "${PS2_BLIT_WGSL}" "${PS2_SMAA_WGSL}" "${PS2_FRAMES_WGSL}")
    target_compile_definitions(ps2runtime PUBLIC PS2_GPU)
    if(EMSCRIPTEN)
        target_compile_options(ps2runtime PUBLIC --use-port=emdawnwebgpu)
        target_link_options(ps2runtime PUBLIC --use-port=emdawnwebgpu)
    else()
        target_include_directories(ps2runtime PRIVATE "${PS2_WGPU_DIR}/include")
        if(WIN32)
            # [Projeto N] Windows (mingw): wgpu-native como DLL
            target_link_libraries(ps2runtime PUBLIC "${PS2_WGPU_DIR}/lib/libwgpu_native.dll.a")
        else()
            target_link_libraries(ps2runtime PUBLIC "${PS2_WGPU_DIR}/lib/libwgpu_native.a" dl pthread m)
        endif()
        if(APPLE)
            target_link_libraries(ps2runtime PUBLIC "-framework Metal" "-framework QuartzCore" "-framework Foundation" "-framework CoreFoundation" "-framework IOKit" "-framework IOSurface" objc)
        endif()
    endif()
endif()

option(PS2_BUILD_TESTS "Build native synthetic runtime tests (no game data required)" OFF)
if(PS2_BUILD_TESTS AND NOT EMSCRIPTEN)
    enable_testing()
    foreach(name IN ITEMS sif_scratchpad kernel_exit_delete_thread gt3_initialization gt3_state vu_clip_flag)
        add_executable(${name}_test tests/${name}_test.cpp)
        target_include_directories(${name}_test PRIVATE runtime/src)
        target_link_libraries(${name}_test PRIVATE ps2runtime)
        add_test(NAME ${name} COMMAND ${name}_test)
    endforeach()
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        add_test(NAME gt3_core COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/gt3_core_test.py")
    endif()
endif()

# Pecas do Montador para Windows (scripts/pacote_windows.sh): tudo menos o codigo traduzido do jogo,
# que cada pessoa gera no proprio computador.
option(PS2_HOST_OBJECTS "Build the game-independent objects and the Windows builder" OFF)
if(PS2_HOST_OBJECTS AND WIN32)
    enable_language(RC)
    find_package(SDL2 REQUIRED)
    add_library(ps2host OBJECT host/main.cpp host/window.cpp host/pn_menu.cpp host/pn_capitulo.cpp host/pn_heroes.cpp host/pn_h3texto.cpp host/pn_ritmo.cpp host/pn_trovao.cpp host/pn_desempenho.cpp host/pn_rede.cpp host/pn_dialogo.cpp host/pn_ui.cpp host/res/un5.rc
        third_party/imgui/imgui.cpp third_party/imgui/imgui_draw.cpp third_party/imgui/imgui_tables.cpp
        third_party/imgui/imgui_widgets.cpp third_party/imgui/backends/imgui_impl_sdl2.cpp
        third_party/imgui/backends/imgui_impl_wgpu.cpp)
    target_include_directories(ps2host PRIVATE third_party/imgui "${PS2_WGPU_DIR}/include")
    target_compile_definitions(ps2host PRIVATE PS2_WINDOW IMGUI_IMPL_WEBGPU_BACKEND_WGPU)
    target_compile_options(ps2host PRIVATE -U_WIN32_WINNT -D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00)
    target_link_libraries(ps2host PRIVATE ps2runtime SDL2::SDL2)
    add_executable(montador WIN32 montador/montador.cpp montador/janela.cpp montador/arte.cpp montador/montador.rc
        third_party/imgui/imgui.cpp third_party/imgui/imgui_draw.cpp third_party/imgui/imgui_tables.cpp
        third_party/imgui/imgui_widgets.cpp third_party/imgui/backends/imgui_impl_sdl2.cpp)
    set_target_properties(montador PROPERTIES OUTPUT_NAME Amaterasu)
    target_include_directories(montador PRIVATE third_party/imgui)
    target_compile_definitions(montador PRIVATE SDL_MAIN_HANDLED)
    target_compile_options(montador PRIVATE -U_WIN32_WINNT -D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00)
    # SDL embutido: o Montador precisa abrir (e explicar o problema) mesmo se a pasta estiver incompleta
    target_link_libraries(montador PRIVATE SDL2::SDL2-static bcrypt comdlg32 shell32 ole32 uuid)
    target_link_options(montador PRIVATE -s)
endif()

if(PS2_GENERATED)
    file(GLOB PS2_UNITS CONFIGURE_DEPENDS "${PS2_GENERATED}/*.cpp")
    add_library(ps2game STATIC ${PS2_UNITS})
    target_include_directories(ps2game PRIVATE "${PS2_GENERATED}")
    target_link_libraries(ps2game PUBLIC ps2runtime)
    target_compile_options(ps2game PRIVATE -Wno-unused-label -Wno-unused-variable)
    set(PS2_GAME_FLAGS "" CACHE STRING "Extra compiler flags for the translated game code, e.g. -O1 for a faster build")
    separate_arguments(PS2_GAME_FLAGS_LIST NATIVE_COMMAND "${PS2_GAME_FLAGS}")
    target_compile_options(ps2game PRIVATE ${PS2_GAME_FLAGS_LIST})

    if(EMSCRIPTEN)
        set(PS2_WEB_ELF "" CACHE FILEPATH "Game executable preloaded as /game/core.elf")
        set(PS2_WEB_BOOT_FILE "" CACHE FILEPATH "Text file holding the argv[0] the game sees, preloaded as /game/boot.txt")
        set(PS2_WEB_PATCHES "" CACHE FILEPATH "Patch list the runtime writes into memory, preloaded as /game/patches.txt")
        add_executable(ps2web host/web.cpp)
        if(PS2_WEB_BOOT_FILE)
            target_link_options(ps2web PRIVATE "SHELL:--preload-file \"${PS2_WEB_BOOT_FILE}@/game/boot.txt\"")
        endif()
        if(PS2_WEB_PATCHES)
            target_link_options(ps2web PRIVATE "SHELL:--preload-file \"${PS2_WEB_PATCHES}@/game/patches.txt\"")
        endif()
        target_link_libraries(ps2web PRIVATE ps2game ps2runtime)
        target_link_options(ps2web PRIVATE --profiling-funcs -sJSPI -sALLOW_MEMORY_GROWTH=1 -sINITIAL_MEMORY=268435456 -sPTHREAD_POOL_SIZE=2 -sALLOW_TABLE_GROWTH=1 -lidbfs.js -sSTACK_SIZE=16777216 -sENVIRONMENT=web
            -sEXPORTED_FUNCTIONS=_main,_ps2web_pad,_ps2web_pad_connected,_ps2web_resize,_ps2web_gpu_ms,_ps2web_frames,_ps2web_primitives,_ps2web_audio_ring,_ps2web_audio_queued_ms,_ps2web_idle_ms,_ps2web_vu_interpreted,_ps2web_quick_state,_ps2web_video_options,_ps2web_stream
            -sEXPORTED_RUNTIME_METHODS=callMain,addRunDependency,removeRunDependency,HEAPU8,ENV
            --shell-file ${CMAKE_SOURCE_DIR}/web/shell.html --preload-file ${PS2_WEB_ELF}@/game/core.elf)
        set_target_properties(ps2web PROPERTIES SUFFIX ".html" LINK_DEPENDS ${CMAKE_SOURCE_DIR}/web/shell.html)
        return()
    endif()

    add_executable(ps2run host/main.cpp)
    target_link_libraries(ps2run PRIVATE ps2game ps2runtime)
    if(WIN32)
        # [Projeto N] icone do executavel (o SDL usa o 1o icone do .exe na janela e na barra de tarefas)
        enable_language(RC)
        target_sources(ps2run PRIVATE host/res/un5.rc)
    endif()
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
        target_sources(ps2run PRIVATE host/profile.cpp)
        target_compile_definitions(ps2run PRIVATE PS2_PROFILE)
    endif()
    find_package(SDL2 QUIET)
    if(SDL2_FOUND AND NOT EMSCRIPTEN)
        target_sources(ps2run PRIVATE host/window.cpp)
        target_compile_definitions(ps2run PRIVATE PS2_WINDOW)
        target_link_libraries(ps2run PRIVATE SDL2::SDL2)
        # [Projeto N] menu de configuracoes (Dear ImGui, MIT) desenhado por cima da imagem pela WebGPU
        target_sources(ps2run PRIVATE host/pn_menu.cpp host/pn_capitulo.cpp host/pn_heroes.cpp host/pn_h3texto.cpp host/pn_ritmo.cpp host/pn_trovao.cpp host/pn_desempenho.cpp host/pn_rede.cpp host/pn_dialogo.cpp host/pn_ui.cpp
            third_party/imgui/imgui.cpp third_party/imgui/imgui_draw.cpp third_party/imgui/imgui_tables.cpp
            third_party/imgui/imgui_widgets.cpp third_party/imgui/backends/imgui_impl_sdl2.cpp
            third_party/imgui/backends/imgui_impl_wgpu.cpp)
        target_include_directories(ps2run PRIVATE third_party/imgui "${PS2_WGPU_DIR}/include")
        target_compile_definitions(ps2run PRIVATE IMGUI_IMPL_WEBGPU_BACKEND_WGPU)
        if(WIN32)
            # os cabecalhos do SDL baixam a versao do Windows para 2003, o que desliga std::mutex/condition_variable do mingw
            target_compile_definitions(ps2run PRIVATE _WIN32_WINNT=0x0A00 WINVER=0x0A00)
        endif()
    endif()
endif()
