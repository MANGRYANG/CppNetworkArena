# CMake 최소 버전 설정
cmake_minimum_required (VERSION 3.20)

# 벤치마크 빌드 여부 설정
option(BUILD_BENCHMARKS "Build collision benchmarks" OFF)

# 벤치마크 빌드 시 vcpkg 선택적 의존성 활성화
if(BUILD_BENCHMARKS)
    list(APPEND VCPKG_MANIFEST_FEATURES "benchmarks")
endif()

# CMake 프로젝트 정의
project(CppNetworkArena VERSION 1.1.0 LANGUAGES CXX)

# 프로젝트 전체 C++ 컴파일 기준 설정
set(CMAKE_CXX_STANDARD 20)                  # C++20 표준 사용
set(CMAKE_CXX_STANDARD_REQUIRED ON)         # 지원되지 않을 경우 낮은 표준으로 대체하지 않고 오류 처리
set(CMAKE_CXX_EXTENSIONS OFF)               # 컴파일러별 확장 방언 대신 ISO C++ 표준 모드 사용

# Visual Studio에서 타깃을 논리적 폴더로 분류할 수 있도록 설정
set_property(GLOBAL PROPERTY USE_FOLDERS ON)

# vcpkg가 설치한 Boost.Asio 패키지 탐색
find_package(Boost CONFIG REQUIRED COMPONENTS asio)

# vcpkg가 설치한 Assimp 패키지 탐색
find_package(assimp CONFIG REQUIRED)

# vcpkg가 설치한 Dear ImGui 패키지 탐색
find_package(imgui CONFIG REQUIRED)

# ---------------------------------------------------------------------------------------------
# Shared
# ---------------------------------------------------------------------------------------------

# 서버-클라이언트 공용 헤더 전용 타깃 생성 (CppNetworkArenaShared)
# INTERFACE 타깃이므로 별도의 .lib 파일은 생성하지 않음
add_library(CppNetworkArenaShared INTERFACE)

# CppNetworkArenaShared를 사용하는 타깃에 공용 헤더 검색 경로를 전달
target_include_directories(CppNetworkArenaShared
    INTERFACE
        ${CMAKE_CURRENT_SOURCE_DIR}/src/shared
)

# 서버와 클라이언트에서 공유하는 자원 등록
target_sources(
    CppNetworkArenaShared
    INTERFACE
        ${CMAKE_CURRENT_SOURCE_DIR}/src/shared/NetworkTypes.h
        ${CMAKE_CURRENT_SOURCE_DIR}/src/shared/network/messages/core/message_header.h
        ${CMAKE_CURRENT_SOURCE_DIR}/src/shared/network/messages/core/message_type.h
        ${CMAKE_CURRENT_SOURCE_DIR}/src/shared/network/messages/core/message_codec.h
        ${CMAKE_CURRENT_SOURCE_DIR}/src/shared/network/messages/payloads/player_input_message.h
        ${CMAKE_CURRENT_SOURCE_DIR}/src/shared/network/messages/payloads/world_state_snapshot_message.h
        ${CMAKE_CURRENT_SOURCE_DIR}/src/shared/network/messages/payloads/player_identity_message.h
)

# ---------------------------------------------------------------------------------------------
# Server
# ---------------------------------------------------------------------------------------------

# 서버 실행 파일 생성 (GameServer.exe)
add_executable(GameServer
    src/server/main.cpp
    src/server/game/room.cpp
    src/server/game/room.h
    src/server/game/room_manager.cpp
    src/server/game/room_manager.h
    src/server/game/player.h
    src/server/game/player.cpp
    src/server/network/server.cpp
    src/server/network/server.h
    src/server/network/session.cpp
    src/server/network/session.h
    src/server/network/session_types.h
    src/server/network/session_manager.h
    src/server/network/session_manager.cpp
)

# GameServer 내부 전용 헤더 검색 경로 추가
target_include_directories(GameServer
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src/server
)

# GameServer 타깃을 빌드할 때 CppNetworkArenaShared 타깃과 함께 필요한 라이브러리를 링크하도록 설정
target_link_libraries(GameServer
    PRIVATE
        CppNetworkArenaShared
        Boost::asio
)

# Visual Studio에서 GameServer 타깃이 Apps 폴더 아래에 표시되도록 설정
set_target_properties(GameServer PROPERTIES FOLDER "Apps")

# ---------------------------------------------------------------------------------------------
# Client
# ---------------------------------------------------------------------------------------------

# 원본 HLSL 셰이더 파일들이 위치한 소스 디렉터리 경로 정의
set(GameClientShaderSourceDirectory
    "${CMAKE_CURRENT_SOURCE_DIR}/src/client/graphics/shaders"
)

# 셰이더 컴파일 결과물이 저장될 출력 디렉터리 경로 정의
set(GameClientShaderOutputDirectory
    "${CMAKE_CURRENT_BINARY_DIR}/shaders"
)

# 클라이언트 런타임 에셋이 위치한 소스 디렉터리 경로 정의
set(GameClientAssetSourceDirectory
    "${CMAKE_CURRENT_SOURCE_DIR}/assets"
)

# 클라이언트 실행 파일과 함께 배치할 에셋 출력 디렉터리 경로 정의
set(GameClientAssetOutputDirectory
    "${CMAKE_CURRENT_BINARY_DIR}/assets"
)

# 셰이더 파일 목록 정의
set(GameClientShaderSources
    "${GameClientShaderSourceDirectory}/VertexShader.hlsl"
    "${GameClientShaderSourceDirectory}/PixelShader.hlsl"
)

# HLSL 파일의 속성을 변경하여 직접 컴파일 시도 차단
set_source_files_properties(${GameClientShaderSources} PROPERTIES HEADER_FILE_ONLY TRUE)

# 클라이언트 실행 파일 생성 (GameClient.exe)
add_executable(GameClient
    src/client/main.cpp
    src/client/application/client_application.cpp
    src/client/application/client_application.h
    src/client/game/client_game_state.cpp
    src/client/game/client_game_state.h
    src/client/graphics/camera/camera.cpp
    src/client/graphics/camera/camera.h
    src/client/graphics/d3d11/d3d11_mesh.cpp
    src/client/graphics/d3d11/d3d11_mesh.h
    src/client/graphics/d3d11/d3d11_renderer.cpp
    src/client/graphics/d3d11/d3d11_renderer.h
    src/client/graphics/d3d11/d3d11_shader_program.cpp
    src/client/graphics/d3d11/d3d11_shader_program.h
    src/client/graphics/d3d11/d3d11_texture.cpp
    src/client/graphics/d3d11/d3d11_texture.h
    src/client/graphics/d3d11/d3d11_vertex_layout.h
    src/client/graphics/material/material_data.h
    src/client/graphics/mesh/mesh_data.h
    src/client/graphics/mesh/mesh_handle.h
    src/client/graphics/mesh/mesh_repository.cpp
    src/client/graphics/mesh/mesh_repository.h
    src/client/graphics/mesh/vertex3d.h
    src/client/graphics/model/loaders/assimp_model_loader.cpp
    src/client/graphics/model/loaders/assimp_model_loader.h
    src/client/graphics/model/model_data.h
    src/client/graphics/render/render_object.h
    src/client/graphics/render/transform3d.cpp
    src/client/graphics/render/transform3d.h
    src/client/graphics/texture/texture_handle.h
    src/client/graphics/texture/texture_repository.cpp
    src/client/graphics/texture/texture_repository.h
    src/client/graphics/ui/network_ui_renderer.cpp
    src/client/graphics/ui/network_ui_renderer.h
    src/client/graphics/ui/game_hud_renderer.cpp
    src/client/graphics/ui/game_hud_renderer.h
    src/client/network/network_client.cpp
    src/client/network/network_client.h
    src/client/platform/client_error_log.cpp
    src/client/platform/client_error_log.h
    src/client/platform/win32_window.cpp
    src/client/platform/win32_window.h
    ${GameClientShaderSources}
)

# HLSL 셰이더 파일이 변경되면 빌드 디렉터리의 shaders 폴더로 복사
add_custom_command(
    OUTPUT
        "${GameClientShaderOutputDirectory}/VertexShader.hlsl"
        "${GameClientShaderOutputDirectory}/PixelShader.hlsl"
    COMMAND
        ${CMAKE_COMMAND} -E make_directory
        "${GameClientShaderOutputDirectory}"
    COMMAND
        ${CMAKE_COMMAND} -E copy_if_different
        "${GameClientShaderSourceDirectory}/VertexShader.hlsl"
        "${GameClientShaderOutputDirectory}/VertexShader.hlsl"
    COMMAND
        ${CMAKE_COMMAND} -E copy_if_different
        "${GameClientShaderSourceDirectory}/PixelShader.hlsl"
        "${GameClientShaderOutputDirectory}/PixelShader.hlsl"
    DEPENDS
        ${GameClientShaderSources}
    COMMENT "GameClient HLSL 셰이더 파일 복사"
    VERBATIM
)

# HLSL 셰이더 파일 복사 작업을 실행할 커스텀 빌드 타겟(GameClientShaders) 추가
add_custom_target(GameClientShaders
    DEPENDS
        "${GameClientShaderOutputDirectory}/VertexShader.hlsl"
        "${GameClientShaderOutputDirectory}/PixelShader.hlsl"
)

# 클라이언트 런타임 에셋을 빌드 디렉터리로 복사하는 커스텀 빌드 타겟(GameClientAssets) 추가
add_custom_target(GameClientAssets
    COMMAND
        ${CMAKE_COMMAND} -E remove_directory
        "${GameClientAssetOutputDirectory}"
    COMMAND
        ${CMAKE_COMMAND} -E make_directory
        "${GameClientAssetOutputDirectory}"
    COMMAND
        ${CMAKE_COMMAND} -E copy_directory
        "${GameClientAssetSourceDirectory}"
        "${GameClientAssetOutputDirectory}"
    COMMENT "GameClient 런타임 에셋 복사"
    VERBATIM
)

# GameClient 타겟이 셰이더 및 런타임 에셋 복사 작업에 의존하도록 설정
add_dependencies(GameClient GameClientShaders GameClientAssets)

# GameClient 내부 전용 헤더 검색 경로 추가
target_include_directories(GameClient
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src/client
)

# 전처리기 매크로 정의
target_compile_definitions(GameClient
    PRIVATE
        WIN32_LEAN_AND_MEAN     # <window.h>에서 불필요한 Windows API 생략
        NOMINMAX                # <windows.h>이 min, max 매크로를 정의하지 않음
)

# GameClient 타깃을 빌드할 때 CppNetworkArenaShared 타깃과 함께 필요한 라이브러리들을 링크하도록 설정
target_link_libraries(GameClient
    PRIVATE
        CppNetworkArenaShared
        Boost::asio
        assimp::assimp
        user32
        shell32
        ole32
        windowscodecs
        shlwapi
        d3d11
        d3dcompiler
        d2d1
        dwrite
        imgui::imgui
)

# Visual Studio에서 GameClient 타깃이 Apps 폴더 아래에 표시되도록 설정
# Release 빌드에서는 Windows GUI 애플리케이션으로 설정
set_target_properties(GameClient PROPERTIES FOLDER "Apps" WIN32_EXECUTABLE "$<CONFIG:Release>")

# 윈도우 환경에서 빌드하는 경우
if(WIN32)
    # 리소스 컴파일러(.rc) 사용 활성화
    enable_language(RC)
    
    # GameClient / GameServer에 대해 리소스 설정 적용
    foreach(target IN ITEMS GameClient GameServer)
        # 타겟에 아이콘 리소스(.rc) 파일 추가
        target_sources(${target} PRIVATE "icons/${target}.rc")
        # .rc 파일 내 리소스 탐색용 포함 경로 추가
        target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/icons")

        # .ico 파일 변경 시 .rc 파일을 다시 컴파일하도록 빌드 의존성 추가
        set_source_files_properties("icons/${target}.rc" PROPERTIES
            # 의존 대상 .ico 파일 경로 지정
            OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/icons/${target}.ico"
        )
    endforeach()
endif()

# ---------------------------------------------------------------------------------------------
# Benchmark
# ---------------------------------------------------------------------------------------------

if(BUILD_BENCHMARKS)
    # vcpkg가 설치한 Google Benchmark 패키지 탐색
    find_package(benchmark CONFIG REQUIRED)

    # 충돌 검사 벤치마크 실행 파일 생성
    add_executable(CollisionBenchmark
        benchmarks/collision_benchmark.cpp
    )

    # Google Benchmark 라이브러리 링크
    target_link_libraries(CollisionBenchmark
        PRIVATE
            benchmark::benchmark
    )

    # Visual Studio에서 Benchmarks 폴더로 분류
    set_target_properties(CollisionBenchmark
        PROPERTIES FOLDER "Benchmarks"
    )
endif()