#include "client_application.h"

#include "graphics/model/loaders/assimp_model_loader.h"

#include <boost/asio/error.hpp>

#include <DirectXMath.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>

namespace
{
    // 클라이언트가 연결할 서버 호스트
    constexpr std::string_view TargetHost = "127.0.0.1";

    // 클라이언트가 연결할 서버 포트
    constexpr std::uint16_t TargetPort = 7777;

    // 렌더 보간을 위해 보관할 최대 월드 상태 스냅샷 수
    constexpr std::size_t MaxWorldStateSnapshotHistorySize = 32;

    // 스냅샷 사이를 안정적으로 보간하기 위한 지연 시간
    using namespace std::chrono_literals;
    constexpr std::chrono::milliseconds WorldStateInterpolationDelay = 64ms;

    // RTT를 주기적으로 측정하기 위한 Ping 메시지 전송 간격
    constexpr std::chrono::milliseconds RttProbeInterval = 500ms;

    // 플레이어의 한 바퀴 회전에 해당하는 라디안 값
    constexpr float FullRotationRadians = 6.28318530717958647692f;

    // DirectX 렌더링 영역으로 사용할 기본 클라이언트 너비
    constexpr int InitialClientWidth = 1280;

    // DirectX 렌더링 영역으로 사용할 기본 클라이언트 높이
    constexpr int InitialClientHeight = 720;

    // 게임 종료 임박 상태를 표시할 잔여 시간 기준
    constexpr int GameTimerWarningThresholdSeconds = 10;

    // Windows 환경에서의 최대 경로 길이를 포함할 수 있는 문자열 버퍼 크기 설정
    constexpr DWORD MaxExecutablePathLength = 32768;

    // 현재 프로세스의 실행 파일을 기준으로 클라이언트 런타임 파일의 절대 경로를 계산하는 함수
    std::filesystem::path ResolveClientRuntimePath(const std::filesystem::path& relativeFilePath)
    {
        std::wstring executablePathBuffer(MaxExecutablePathLength, L'\0');

        // 현재 프로세스의 실행 파일 경로 저장
        const DWORD executablePathLength = GetModuleFileNameW
        (
            nullptr,
            executablePathBuffer.data(),
            static_cast<DWORD>(executablePathBuffer.size())
        );

        if (executablePathLength == 0 || executablePathLength >= static_cast<DWORD>(executablePathBuffer.size()))
        {
            return {};
        }

        // 경로 버퍼 크기 재조정
        executablePathBuffer.resize(executablePathLength);

        // 클라이언트 런타임 파일의 절대 경로 반환
        return std::filesystem::path(executablePathBuffer).parent_path()/relativeFilePath;
    }

    // 클라이언트 연결 상태에 대응하는 문자열을 반환하는 함수
    const char* GetConnectionStateText(const cna::client::NetworkClient::ConnectionState connectionState) noexcept
    {
        using ConnectionState = cna::client::NetworkClient::ConnectionState;

        switch (connectionState)
        {
        case ConnectionState::Disconnected:
            return "Disconnected";

        case ConnectionState::Resolving:
            return "Resolving";

        case ConnectionState::Connecting:
            return "Connecting";

        case ConnectionState::Connected:
            return "Connected";
            
        default:
            return "Unknown";
        }
    }
}

namespace cna::client
{
    ClientApplication::ClientApplication(const HINSTANCE hInstance)
        : networkClient_(std::make_shared<NetworkClient>(ioContext_)), window_(hInstance)
    {
    }

    ClientApplication::~ClientApplication()
    {
        Shutdown();
    }

    ClientExitCode ClientApplication::Run()
    {
        // 애플리케이션이 이미 실행 중이거나 Win32 윈도우가 이미 생성되어 있는 경우
        if (running_ || window_.IsCreated())
        {
            return ClientExitCode::InitializationFailed;
        }

        // DirectX Swap Chain이 사용할 Win32 윈도우 생성
        if (!window_.Create(L"CppNetworkArena", InitialClientWidth, InitialClientHeight))
        {
            // Win32 윈도우 생성 실패 메시지 출력
            std::cerr << "[GameClient] Failed to create Win32 window" << '\n';

            return ClientExitCode::WindowCreationFailed;
        }

        // 실행 파일을 기준으로 정점 셰이더 경로 계산
        const std::filesystem::path vertexShaderPath = ResolveClientRuntimePath("shaders/VertexShader.hlsl");

        // 실행 파일을 기준으로 픽셀 셰이더 경로 계산
        const std::filesystem::path pixelShaderPath = ResolveClientRuntimePath("shaders/PixelShader.hlsl");

        if (vertexShaderPath.empty() || pixelShaderPath.empty())
        {
            std::cerr << "[GameClient] Failed to resolve shader file paths" << '\n';

            Shutdown();

            return ClientExitCode::GraphicsInitializationFailed;
        }

        // 렌더러에 전달할 윈도우 정보와 셰이더 경로 구성
        const D3D11RendererInitializeInfo rendererInitializeInfo =
        {
            window_.GetHandle(),
            InitialClientWidth,
            InitialClientHeight,
            vertexShaderPath,
            pixelShaderPath
        };

        // 생성된 Win32 윈도우를 대상으로 DirectX 11 그래픽 자원 초기화
        if (!renderer_.Initialize(rendererInitializeInfo))
        {
            // 초기화 실패 메시지 출력
            std::cerr << "[GameClient] Failed to initialize DirectX 11 renderer" << '\n';

            // 애플리케이션 종료
            Shutdown();

            return ClientExitCode::GraphicsInitializationFailed;
        }

        // DirectX 11 스왑 체인을 기반으로 게임 HUD 렌더러 초기화
        if (!gameHudRenderer_.Initialize(renderer_.GetDevice(), renderer_.GetSwapChain()))
        {
            std::cerr << "[GameClient] Failed to initialize game HUD renderer" << '\n';

            Shutdown();

            return ClientExitCode::UiInitializationFailed;
        }

        // Win32 및 DirectX 11 자원을 기반으로 네트워크 UI 렌더러 초기화
        if (!networkUiRenderer_.Initialize(window_.GetHandle(), renderer_.GetDevice(), renderer_.GetDeviceContext()))
        {
            std::cerr << "[GameClient] Failed to initialize network UI renderer" << '\n';

            Shutdown();

            return ClientExitCode::UiInitializationFailed;
        }

        // Win32 메시지를 네트워크 UI 렌더러에 전달하는 콜백 등록
        window_.SetMessageCallback
        (
            [this](HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
            {
                return networkUiRenderer_.HandleWindowMessage(hwnd, uMsg, wParam, lParam);
            }
        );

        // 애플리케이션에서 사용할 메쉬와 렌더 객체 생성
        if (!InitializeRenderResources())
        {
            Shutdown();

            return ClientExitCode::ResourceLoadingFailed;
        }

        // Win32 윈도우를 화면에 표시 
        window_.Show();

        // 클라이언트 영역 크기 변경 이벤트 콜백 등록
        window_.SetResizeCallback
        (
            [this](const std::uint32_t clientWidth, const std::uint32_t clientHeight) noexcept
            {
                HandleWindowResized(clientWidth, clientHeight);
            }
        );

        running_ = true;
        exitCode_ = ClientExitCode::Success;

        std::cout << "CppNetworkArena GameClient starting..." << '\n';

        // 서버에 클라이언트 연결
        if (!StartConnection())
        {
            // 서버에 연결하지 못한 경우 실패 메시지 출력
            std::cerr << "[NetworkClient] Connection request was rejected." << '\n';

            RequestExit(ClientExitCode::ConnectionFailed);
        }

        // 애플리케이션 실행 루프 시작
        while (running_)
        {
            // OS 메시지 확인 및 처리
            window_.ProcessMessages(running_);

            if (!running_)
            {
                break;
            }

            // 대기 중인 네트워크 완료 이벤트 일괄 처리
            ProcessNetworkEvents();

            if (!running_)
            {
                break;
            }

            Update();

            // 애플리케이션 화면 렌더링
            if (!Render())
            {
                break;
            }
        }

        // 애플리케이션 종료
        Shutdown();

        return exitCode_;
    }

    bool ClientApplication::InitializeRenderResources()
    {
        // 아레나 맵 FBX 파일의 절대 경로 계산
        const std::filesystem::path arenaMapPath = ResolveClientRuntimePath("assets/meshes/environments/map01.fbx");

        if (arenaMapPath.empty())
        {
            std::cerr
                << "[GameClient] Failed to resolve client asset directory"
                << '\n';

            return false;
        }

        // 아레나 맵 FBX를 CPU 모델 데이터로 변환
        AssimpModelLoadResult loadResult = LoadStaticModelData(arenaMapPath);

        if (!loadResult.Succeeded())
        {
            std::cerr
                << "[GameClient] Failed to load arena FBX model: "
                << loadResult.errorMessage
                << '\n';

            return false;
        }

        const ModelMeshData& mapMesh = loadResult.modelData.meshes.front();

        // 아레나 맵 메쉬를 메쉬 저장소에 등록하고 핸들 추출
        arenaMapMeshHandle_ = CreateMeshResource(mapMesh.meshData);

        if (!arenaMapMeshHandle_.IsValid())
        {
            std::cerr
                << "[GameClient] Failed to create arena mesh resource: "
                << mapMesh.name
                << '\n';

            return false;
        }

        // 아레나 맵 메쉬가 참조하는 머티리얼이 있으면 기본 색상 및 노멀 맵 텍스처 생성
        if (mapMesh.materialIndex != InvalidMaterialIndex)
        {
            if (mapMesh.materialIndex >= loadResult.modelData.materials.size())
            {
                std::cerr
                    << "[GameClient] Arena mesh references invalid material index"
                    << ": materialIndex=" << mapMesh.materialIndex
                    << '\n';

                return false;
            }

            const ModelMaterialData& mapMaterial = loadResult.modelData.materials[mapMesh.materialIndex];

            // 기본 색상 텍스처가 연결된 머티리얼이면 GPU 텍스처 리소스를 생성하고 텍스처 저장소에 등록
            if (mapMaterial.baseColorTextureIndex != InvalidTextureIndex)
            {
                if (mapMaterial.baseColorTextureIndex >= loadResult.modelData.textures.size())
                {
                    std::cerr
                        << "[GameClient] Arena material references invalid Base Color texture index"
                        << ": textureIndex=" << mapMaterial.baseColorTextureIndex
                        << '\n';

                    return false;
                }

                const ModelTextureData& baseColorTextureData = loadResult.modelData.textures[mapMaterial.baseColorTextureIndex];

                arenaMapBaseColorTextureHandle_ = CreateTextureResource(baseColorTextureData);

                if (!arenaMapBaseColorTextureHandle_.IsValid())
                {
                    std::cerr
                        << "[GameClient] Failed to create arena Base Color texture resource"
                        << ": source=" << baseColorTextureData.sourceReference
                        << '\n';

                    return false;
                }
            }

            // 노멀 맵 텍스처가 연결된 머티리얼이면 GPU 텍스처 리소스를 생성하고 텍스처 저장소에 등록
            if (mapMaterial.normalMapTextureIndex != InvalidTextureIndex)
            {
                if (mapMaterial.normalMapTextureIndex >= loadResult.modelData.textures.size())
                {
                    std::cerr
                        << "[GameClient] Arena material references invalid Normal texture index"
                        << ": textureIndex=" << mapMaterial.normalMapTextureIndex
                        << '\n';

                    return false;
                }

                const ModelTextureData& normalTextureData = loadResult.modelData.textures[mapMaterial.normalMapTextureIndex];

                arenaMapNormalMapTextureHandle_ = CreateTextureResource(normalTextureData);

                if (!arenaMapNormalMapTextureHandle_.IsValid())
                {
                    std::cerr
                        << "[GameClient] Failed to create arena Normal texture resource"
                        << ": source=" << normalTextureData.sourceReference
                        << '\n';

                    return false;
                }
            }
        }

        // 플레이어 FBX 파일의 절대 경로 계산
        const std::filesystem::path playerModelPath = ResolveClientRuntimePath("assets/meshes/players/player.fbx");

        if (playerModelPath.empty())
        {
            std::cerr
                << "[GameClient] Failed to resolve player model path"
                << '\n';

            return false;
        }

        // 플레이어 FBX를 CPU 모델 데이터로 변환
        AssimpModelLoadResult playerLoadResult = LoadStaticModelData(playerModelPath);

        if (!playerLoadResult.Succeeded())
        {
            std::cerr
                << "[GameClient] Failed to load player FBX model: "
                << playerLoadResult.errorMessage
                << '\n';

            return false;
        }

        const ModelMeshData& playerMesh = playerLoadResult.modelData.meshes.front();

        // 모든 플레이어가 공유할 메쉬를 메쉬 저장소에 등록하고 핸들 추출
        playerMeshHandle_ = CreateMeshResource(playerMesh.meshData);

        if (!playerMeshHandle_.IsValid())
        {
            std::cerr
                << "[GameClient] Failed to create player mesh resource: "
                << playerMesh.name
                << '\n';

            return false;
        }

        // 화염 측 플레이어의 기본 색상 텍스처 파일 경로 계산
        const std::filesystem::path flameBaseColorTexturePath =
            ResolveClientRuntimePath("assets/textures/players/player_flame_texture.png");

        // 화염 측 플레이어의 노멀 텍스처 파일 경로 계산
        const std::filesystem::path flameNormalMapTexturePath =
            ResolveClientRuntimePath("assets/textures/players/player_flame_texture_normal.png");

        // 서리 측 플레이어의 기본 색상 텍스처 파일 경로 계산
        const std::filesystem::path frostBaseColorTexturePath =
            ResolveClientRuntimePath("assets/textures/players/player_frost_texture.png");

        // 서리 측 플레이어의 노멀 텍스처 파일 경로 계산
        const std::filesystem::path frostNormalMapTexturePath =
            ResolveClientRuntimePath("assets/textures/players/player_frost_texture_normal.png");

        if (flameBaseColorTexturePath.empty() || flameNormalMapTexturePath.empty() ||
            frostBaseColorTexturePath.empty() || frostNormalMapTexturePath.empty()
            )
        {
            std::cerr
                << "[GameClient] Failed to resolve player texture paths"
                << '\n';

            return false;
        }

        // 화염 측 플레이어의 기본 색상 텍스처를 텍스처 저장소에 등록
        flamePlayerTextureSet_.baseColorTextureHandle = CreateTextureResource(flameBaseColorTexturePath);

        if (!flamePlayerTextureSet_.baseColorTextureHandle.IsValid())
        {
            std::cerr
                << "[GameClient] Failed to create flame player Base Color texture resource"
                << ": source=" << flameBaseColorTexturePath
                << '\n';

            return false;
        }

        // 화염 측 플레이어의 노멀 텍스처를 텍스처 저장소에 등록
        flamePlayerTextureSet_.normalTextureHandle = CreateTextureResource(flameNormalMapTexturePath);

        if (!flamePlayerTextureSet_.normalTextureHandle.IsValid())
        {
            std::cerr
                << "[GameClient] Failed to create flame player Normal texture resource"
                << ": source=" << flameNormalMapTexturePath
                << '\n';

            return false;
        }

        // 서리 측 플레이어의 기본 색상 텍스처를 텍스처 저장소에 등록
        frostPlayerTextureSet_.baseColorTextureHandle = CreateTextureResource(frostBaseColorTexturePath);

        if (!frostPlayerTextureSet_.baseColorTextureHandle.IsValid())
        {
            std::cerr
                << "[GameClient] Failed to create frost player Base Color texture resource"
                << ": source=" << frostBaseColorTexturePath
                << '\n';

            return false;
        }

        // 서리 측 플레이어의 노멀 텍스처를 텍스처 저장소에 등록
        frostPlayerTextureSet_.normalTextureHandle = CreateTextureResource(frostNormalMapTexturePath);

        if (!frostPlayerTextureSet_.normalTextureHandle.IsValid())
        {
            std::cerr
                << "[GameClient] Failed to create frost player Normal texture resource"
                << ": source=" << frostNormalMapTexturePath
                << '\n';

            return false;
        }

        // 아레나 맵 렌더 객체 구성
        RenderObject arenaMapObject;

        arenaMapObject.meshHandle = arenaMapMeshHandle_;
        arenaMapObject.baseColorTextureHandle = arenaMapBaseColorTextureHandle_;
        arenaMapObject.normalMapTextureHandle = arenaMapNormalMapTextureHandle_;

        // 일반 렌더 객체 목록에 아레나 맵 렌더 객체 등록
        renderObjects_.push_back(arenaMapObject);

        return true;
    }

    RenderObject ClientApplication::CreatePlayerRenderObject(const cna::network::PlayerStateSnapshot& playerState) const
    {
        RenderObject renderObject;

        // 모든 플레이어가 공유하는 공용 메쉬 핸들 등록
        renderObject.meshHandle = playerMeshHandle_;

        // 서버에서 전달받은 플레이어 진영에 따라 외형 텍스처 등록
        if (playerState.side == cna::PlayerSide::Flame)
        {
            renderObject.baseColorTextureHandle = flamePlayerTextureSet_.baseColorTextureHandle;
            renderObject.normalMapTextureHandle = flamePlayerTextureSet_.normalTextureHandle;
        }
        else if (playerState.side == cna::PlayerSide::Frost)
        {
            renderObject.baseColorTextureHandle = frostPlayerTextureSet_.baseColorTextureHandle;
            renderObject.normalMapTextureHandle = frostPlayerTextureSet_.normalTextureHandle;
        }

        return renderObject;
    }

    void ClientApplication::SynchronizePlayerRenderObjects(const cna::network::WorldStateSnapshot& worldState)
    {
        // 최신 월드 상태를 기준으로 구성할 플레이어 렌더 엔트리 목록 생성
        std::vector<PlayerRenderEntry> synchronizedPlayerRenderEntries;

        // 최신 월드 상태의 플레이어 수만큼 공간 예약
        synchronizedPlayerRenderEntries.reserve(worldState.players.size());

        // 최신 월드 상태의 모든 플레이어를 렌더 엔트리 목록에 동기화
        for (const cna::network::PlayerStateSnapshot& playerState : worldState.players)
        {
            PlayerRenderEntry* existingPlayerRenderEntry = nullptr;

            // 동일한 Player ID를 사용하는 기존 플레이어 렌더 엔트리 검색
            for (PlayerRenderEntry& playerRenderEntry : playerRenderEntries_)
            {
                if (playerRenderEntry.playerId == playerState.playerId)
                {
                    existingPlayerRenderEntry = &playerRenderEntry;

                    break;
                }
            }

            // 일치하는 플레이어 렌더 엔트리가 존재하는 경우 재사용
            if (existingPlayerRenderEntry)
            {
                synchronizedPlayerRenderEntries.push_back
                (
                    std::move(*existingPlayerRenderEntry)
                );
            }
            // 일치하는 플레이어 렌더 엔트리를 찾을 수 없는 경우 새로 생성
            else
            {
                synchronizedPlayerRenderEntries.push_back
                (
                    PlayerRenderEntry
                    {
                        playerState.playerId,
                        CreatePlayerRenderObject(playerState)
                    }
                );
            }

            PlayerRenderEntry& synchronizedPlayerRenderEntry = synchronizedPlayerRenderEntries.back();

            // 서버에서 전달받은 최신 플레이어 위치를 렌더 객체에 적용
            synchronizedPlayerRenderEntry.renderObject.transform.position =
            {
                playerState.positionX,
                playerState.positionY,
                playerState.positionZ
            };

            // 플레이어가 이동 중인 경우 서버 방향을 기준으로 플레이어 렌더 방향 설정
            if (playerState.directionX != 0.0f || playerState.directionY != 0.0f)
            {
                synchronizedPlayerRenderEntry.renderObject.transform.rotationRadians.z = std::atan2(playerState.directionX, -playerState.directionY);
            }
        }

        // 최신 월드 상태에 대응하는 플레이어 렌더 엔트리 목록으로 교체
        playerRenderEntries_.swap(synchronizedPlayerRenderEntries);
    }

    void ClientApplication::UpdateWorldStateInterpolationSelection() noexcept
    {
        // 이전 프레임에서 계산한 보간 구간 초기화
        worldStateInterpolationSelection_ = {};

        // 두 스냅샷 사이를 보간할 수 없는 경우
        if (worldStateSnapshotHistory_.size() < 2)
        {
            return;
        }

        // 플레이어 렌더 시점 계산
        const std::chrono::steady_clock::time_point renderTime = std::chrono::steady_clock::now() - WorldStateInterpolationDelay;

        // 렌더 시점 전후의 스냅샷 탐색
        for (std::size_t index = 1; index < worldStateSnapshotHistory_.size(); ++index)
        {
            const BufferedWorldStateSnapshot& previousSnapshot = worldStateSnapshotHistory_[index - 1];

            const BufferedWorldStateSnapshot& nextSnapshot = worldStateSnapshotHistory_[index];

            // 렌더 시점이 두 스냅샷 사이에 존재하지 않는 경우
            if (renderTime < previousSnapshot.receivedAt || renderTime > nextSnapshot.receivedAt)
            {
                continue;
            }

            // 선정된 전후 스냅샷의 시간 간격 계산
            const float snapshotIntervalSeconds = std::chrono::duration<float>(nextSnapshot.receivedAt - previousSnapshot.receivedAt).count();

            float alpha = 1.0f;

            // 스냅샷 구간에서의 렌더 시각에 대한 상대 위치 계산
            if (snapshotIntervalSeconds > 0.0f)
            {
                const float elapsedSeconds = std::chrono::duration<float>(renderTime - previousSnapshot.receivedAt).count();

                alpha = std::clamp(elapsedSeconds / snapshotIntervalSeconds, 0.0f, 1.0f);
            }

            worldStateInterpolationSelection_ = {index - 1, index, alpha, true};

            return;
        }
    }

    void ClientApplication::ApplyInterpolatedPlayerStates() noexcept
    {
        // 현재 프레임에서 사용할 유효한 보간 구간이 없는 경우 플레이어 상태를 갱신하지 않음
        if (!worldStateInterpolationSelection_.isValid)
        {
            return;
        }

        const cna::network::WorldStateSnapshot& previousWorldState = worldStateSnapshotHistory_[worldStateInterpolationSelection_.previousSnapshotIndex].worldState;
        const cna::network::WorldStateSnapshot& nextWorldState = worldStateSnapshotHistory_[worldStateInterpolationSelection_.nextSnapshotIndex].worldState;
        const float alpha = worldStateInterpolationSelection_.alpha;

        // 현재 존재하는 모든 플레이어 렌더 엔트리의 상태를 보간된 월드 상태에 맞추어 갱신
        for (PlayerRenderEntry& playerRenderEntry : playerRenderEntries_)
        {
            const cna::network::PlayerStateSnapshot* previousPlayerState = nullptr;
            const cna::network::PlayerStateSnapshot* nextPlayerState = nullptr;

            // 이전 스냅샷에서 동일한 Player ID의 상태 검색
            for (const cna::network::PlayerStateSnapshot& playerState : previousWorldState.players)
            {
                if (playerState.playerId == playerRenderEntry.playerId)
                {
                    previousPlayerState = &playerState;

                    break;
                }
            }

            // 다음 스냅샷에서 동일한 Player ID의 상태 검색
            for (const cna::network::PlayerStateSnapshot& playerState : nextWorldState.players)
            {
                if (playerState.playerId == playerRenderEntry.playerId)
                {
                    nextPlayerState = &playerState;

                    break;
                }
            }

            // 두 스냅샷 모두에서 플레이어 상태를 찾은 경우에만 플레이어 상태 보간
            if (!previousPlayerState || !nextPlayerState)
            {
                continue;
            }

            // 플레이어 위치 보간
            playerRenderEntry.renderObject.transform.position =
            {
                previousPlayerState->positionX + (nextPlayerState->positionX - previousPlayerState->positionX) * alpha,
                previousPlayerState->positionY + (nextPlayerState->positionY - previousPlayerState->positionY) * alpha,
                previousPlayerState->positionZ + (nextPlayerState->positionZ - previousPlayerState->positionZ) * alpha
            };

            // 전후 스냅샷의 이동 상태 확인
            const bool previousPlayerMoving = previousPlayerState->directionX != 0.0f || previousPlayerState->directionY != 0.0f;
            const bool nextPlayerMoving = nextPlayerState->directionX != 0.0f || nextPlayerState->directionY != 0.0f;

            // 두 스냅샷 모두 정지 상태인 경우 기존 렌더 방향 유지
            if (!previousPlayerMoving && !nextPlayerMoving)
            {
                continue;
            }

            // 전후 스냅샷에서의 플레이어 이동 방향을 기반으로 Z축 기준 회전각 계산
            const float previousFacingAngleRadians = std::atan2(previousPlayerState->directionX, -previousPlayerState->directionY);
            const float nextFacingAngleRadians = std::atan2(nextPlayerState->directionX, -nextPlayerState->directionY);

            // 이전 스냅샷에서 정지 상태였던 경우 새 이동 방향을 바로 적용
            if (!previousPlayerMoving)
            {
                playerRenderEntry.renderObject.transform.rotationRadians.z = nextFacingAngleRadians;

                continue;
            }

            // 이후 스냅샷이 정지 상태인 경우 기존의 회전각 유지
            if (!nextPlayerMoving)
            {
                playerRenderEntry.renderObject.transform.rotationRadians.z = previousFacingAngleRadians;

                continue;
            }

            // 각도 경계를 넘어갈 때 가장 짧은 회전 방향으로 보간할 각도 차이 계산
            const float shortestAngleDelta =
                std::remainder
                (
                    nextFacingAngleRadians - previousFacingAngleRadians,
                    FullRotationRadians
                );

            // 플레이어 회전 보간
            playerRenderEntry.renderObject.transform.rotationRadians.z = previousFacingAngleRadians + shortestAngleDelta * alpha;
        }
    }

    MeshHandle ClientApplication::CreateMeshResource(const MeshData& meshData)
    {
        // CPU 메쉬 데이터를 사용하여 GPU 메쉬 생성
        std::unique_ptr<D3D11Mesh> mesh = renderer_.CreateMesh(meshData);

        if (!mesh)
        {
            return {};
        }

        // 생성한 GPU 메쉬의 소유권을 저장소로 이전하고 핸들 반환
        return meshRepository_.AddMesh(std::move(mesh));
    }

    TextureHandle ClientApplication::CreateTextureResource(const ModelTextureData& textureData)
    {
        std::unique_ptr<D3D11Texture> texture;

        // FBX 파일에 내장된 텍스처는 압축 여부에 따라 내장 데이터를 사용한 WIC 디코딩 또는 원시 BGRA 데이터 변환을 거쳐 생성
        if (textureData.IsEmbedded())
        {
            if (textureData.IsCompressedEmbedded())
            {
                texture = renderer_.CreateTextureFromEncodedMemory(textureData.embeddedData);
            }
            else
            {
                texture = renderer_.CreateTextureFromBgraPixels
                (
                    textureData.width,
                    textureData.height,
                    textureData.embeddedData
                );
            }
        }
        else
        {
            // 외부 경로의 텍스처는 Assimp 로더를 통해 계산한 파일 경로를 사용한 WIC 디코딩을 거쳐 생성
            texture = renderer_.CreateTextureFromFile(textureData.filePath);
        }

        if (!texture)
        {
            return {};
        }

        // 생성된 GPU 텍스처 리소스를 텍스처 저장소에 등록
        return textureRepository_.AddTexture(std::move(texture));
    }

    TextureHandle ClientApplication::CreateTextureResource(const std::filesystem::path& textureFilePath)
    {
        // 파일 경로 기반으로 WIC 디코딩을 수행하여 GPU 텍스처 리소스 생성
        std::unique_ptr<D3D11Texture> texture = renderer_.CreateTextureFromFile(textureFilePath);

        if (!texture)
        {
            return {};
        }

        // 생성된 GPU 텍스처 리소스를 텍스처 저장소에 등록
        return textureRepository_.AddTexture(std::move(texture));
    }

    bool ClientApplication::DrawRenderObject(const RenderObject& renderObject)
    {
        // 렌더 객체가 참조하는 GPU 메쉬 조회
        const D3D11Mesh* const mesh = meshRepository_.FindMesh(renderObject.meshHandle);

        // 렌더 객체가 참조하는 GPU 메쉬를 찾지 못한 경우
        if (!mesh)
        {
            std::cerr
                << "[GameClient] Cannot find render object mesh"
                << '\n';

            RequestExit(ClientExitCode::RenderingFailed);

            return false;
        }

        const D3D11Texture* baseColorTexture = nullptr;

        // 렌더 객체가 기본 색상 텍스처를 참조하는 경우 GPU 텍스처 리소스 조회
        if (renderObject.baseColorTextureHandle.IsValid())
        {
            baseColorTexture = textureRepository_.FindTexture(renderObject.baseColorTextureHandle);

            if (!baseColorTexture)
            {
                std::cerr
                    << "[GameClient] Cannot find render object Base Color texture"
                    << '\n';

                RequestExit(ClientExitCode::RenderingFailed);

                return false;
            }
        }

        const D3D11Texture* normalMapTexture = nullptr;

        // 렌더 객체가 노멀 맵 텍스처를 참조하는 경우 GPU 텍스처 리소스 조회
        if (renderObject.normalMapTextureHandle.IsValid())
        {
            normalMapTexture = textureRepository_.FindTexture(renderObject.normalMapTextureHandle);

            if (!normalMapTexture)
            {
                std::cerr
                    << "[GameClient] Cannot find render object Normal texture"
                    << '\n';

                RequestExit(ClientExitCode::RenderingFailed);

                return false;
            }
        }

        // 객체별 월드 변환 행렬과 기본 색상 및 노멀 텍스처를 적용하여 렌더 객체 출력
        if (!renderer_.DrawMesh(*mesh, baseColorTexture, normalMapTexture, renderObject.transform.GetWorldMatrix()))
        {
            std::cerr
                << "[GameClient] Failed to draw render object"
                << '\n';

            RequestExit(ClientExitCode::RenderingFailed);

            return false;
        }

        return true;
    }

    bool ClientApplication::DrawWaitingHud()
    {
        // 상대 플레이어 대기 상태 HUD 렌더링 시작
        if (!gameHudRenderer_.BeginFrame())
        {
            std::cerr << "[GameClient] Failed to begin waiting HUD frame" << '\n';

            RequestExit(ClientExitCode::RenderingFailed);

            return false;
        }

        // 상대 플레이어 대기 상태 출력
        gameHudRenderer_.DrawText
        (
            L"WAITING FOR OPPONENT...",
            GameHudTextStyle::Waiting,
            240.0f,
            300.0f,
            800.0f,
            120.0f
        );

        // 상대 플레이어 대기 상태 HUD 렌더링 종료
        if (!gameHudRenderer_.EndFrame())
        {
            std::cerr << "[GameClient] Failed to render waiting HUD" << '\n';

            RequestExit(ClientExitCode::RenderingFailed);

            return false;
        }

        return true;
    }

    bool ClientApplication::DrawGameHud(const cna::network::WorldStateSnapshot& worldState, const bool isLocalPlayerAttacking)
    {
        // 서버에서 전달된 전체 게임 잔여 시간을 정수 형태 초로 변환
        const int gameRemainingSeconds = static_cast<int>(std::ceil(worldState.gameRemainingSeconds));

        // 전체 게임 잔여 시간을 나타내는 문자열
        const std::wstring gameRemainingTimeText = std::to_wstring(gameRemainingSeconds);

        // 전체 게임 잔여 시간에 따른 텍스트 색상 결정
        const GameHudTextColor gameTimerTextColor =
            gameRemainingSeconds < GameTimerWarningThresholdSeconds
            ? GameHudTextColor::Warning
            : GameHudTextColor::Default;

        // Flame 진영의 현재 점수를 나타내는 문자열
        const std::wstring flameScoreText = L"FLAME: " + std::to_wstring(worldState.flameScore);
        // Frost 진영의 현재 점수를 나타내는 문자열
        const std::wstring frostScoreText = L"FROST: " + std::to_wstring(worldState.frostScore);

        // 로컬 플레이어의 현재 공수 상태를 나타내는 문자열
        const std::wstring_view roleText = isLocalPlayerAttacking ? L"ATTACK" : L"DEFENSE";

        // 서버에서 전달된 공수 전환 잔여 시간을 소수점 한 자리 문자열로 변환
        std::wostringstream attackRoleSwitchTimeStream;
        attackRoleSwitchTimeStream << std::fixed << std::setprecision(1) << worldState.attackRoleSwitchRemainingSeconds;

        // 공수 전환까지 잔여 시간을 나타내는 문자열
        const std::wstring attackRoleSwitchTimeText = attackRoleSwitchTimeStream.str();

        // 게임 진행 HUD 렌더링 시작
        if (!gameHudRenderer_.BeginFrame())
        {
            std::cerr << "[GameClient] Failed to begin game HUD frame" << '\n';

            RequestExit(ClientExitCode::RenderingFailed);

            return false;
        }

        // Flame 진영의 현재 점수 출력
        gameHudRenderer_.DrawText
        (
            flameScoreText,
            GameHudTextStyle::Score,
            100.0f,
            32.0f,
            200.0f,
            32.0f
        );

        // Frost 진영의 현재 점수 출력
        gameHudRenderer_.DrawText
        (
            frostScoreText,
            GameHudTextStyle::Score,
            980.0f,
            32.0f,
            200.0f,
            32.0f
        );

        // 전체 게임 잔여 시간 출력
        gameHudRenderer_.DrawText
        (
            gameRemainingTimeText,
            GameHudTextStyle::GameTimer,
            540.0f,
            64.0f,
            200.0f,
            32.0f,
            gameTimerTextColor
        );

        // 로컬 플레이어의 현재 공수 역할 출력
        gameHudRenderer_.DrawText
        (
            roleText,
            GameHudTextStyle::Role,
            540.0f,
            624.0f,
            200.0f,
            32.0f
        );

        // 다음 공수 전환까지 남은 시간 출력
        gameHudRenderer_.DrawText
        (
            attackRoleSwitchTimeText,
            GameHudTextStyle::RoleSwitchTimer,
            540.0f,
            656.0f,
            200.0f,
            32.0f
        );

        // 게임 진행 HUD 렌더링 종료
        if (!gameHudRenderer_.EndFrame())
        {
            std::cerr << "[GameClient] Failed to render game HUD" << '\n';

            RequestExit(ClientExitCode::RenderingFailed);

            return false;
        }

        return true;
    }

    bool ClientApplication::DrawGameResultHud(const cna::network::WorldStateSnapshot& worldState, cna::PlayerSide localPlayerSide)
    {
        // 승리 진영이 존재하지 않는 경우 무승부로 처리
        std::wstring_view resultText = L"DRAW";

        // 승리 진영이 존재하는 경우 로컬 플레이어 진영과 비교하여 승패 결정
        if (worldState.winningSide != cna::PlayerSide::None)
        {
            resultText =
                worldState.winningSide == localPlayerSide
                ? L"WIN!!"
                : L"LOSE..";
        }

        // 최종 진영별 점수를 나타내는 문자열
        const std::wstring finalScoreText =
            L"FLAME: " + std::to_wstring(worldState.flameScore) +
            L"    " +
            L"FROST: " + std::to_wstring(worldState.frostScore);

        // 게임 종료 HUD 렌더링 시작
        if (!gameHudRenderer_.BeginFrame())
        {
            std::cerr << "[GameClient] Failed to begin game result HUD frame" << '\n';

            RequestExit(ClientExitCode::RenderingFailed);

            return false;
        }

        // 로컬 플레이어의 게임 결과 출력
        gameHudRenderer_.DrawText
        (
            resultText,
            GameHudTextStyle::Result,
            240.0f,
            260.0f,
            800.0f,
            100.0f
        );

        // 최종 진영별 점수 출력
        gameHudRenderer_.DrawText
        (
            finalScoreText,
            GameHudTextStyle::Score,
            390.0f,
            360.0f,
            500.0f,
            48.0f
        );

        // 게임 종료 HUD 렌더링 종료
        if (!gameHudRenderer_.EndFrame())
        {
            std::cerr << "[GameClient] Failed to render game result HUD" << '\n';

            RequestExit(ClientExitCode::RenderingFailed);

            return false;
        }

        return true;
    }

    bool ClientApplication::StartConnection()
    {
        return networkClient_->Connect
        (
            TargetHost,
            TargetPort,
            [this](const boost::asio::ip::tcp::endpoint& endpoint)
            {
                HandleConnected(endpoint);
            },
            [this](const boost::system::error_code& error)
            {
                HandleConnectionFailed(error);
            },
            [this](const boost::system::error_code& error)
            {
                HandleDisconnected(error);
            },
            [this](const cna::network::PlayerIdentityPayload& identity)
            {
                HandlePlayerIdentity(identity);
            },
            [this](const cna::network::WorldStateSnapshot& snapshot)
            {
                HandleWorldStateSnapshot(snapshot);
            }
        );
    }

    void ClientApplication::ProcessNetworkEvents()
    {
        // 대기 중인 네트워크 완료 이벤트 핸들러 일괄 실행
        ioContext_.poll();
    }

    void ClientApplication::Shutdown() noexcept
    {
        // 애플리케이션 실행 루프 중지
        running_ = false;

        // 애플리케이션 종료 과정에서 Win32 메시지가 네트워크 UI에 전달되지 않도록 콜백 연결 해제
        window_.SetMessageCallback({});

        // 애플리케이션 종료 과정에서 크기 변경 콜백이 렌더러를 호출하지 않도록 콜백 연결 해제
        window_.SetResizeCallback({});

        // 네트워크 연결 해제
        if (networkClient_ && (networkClient_->GetConnectionState() != NetworkClient::ConnectionState::Disconnected))
        {
            networkClient_->Disconnect();
        }

        // GPU 메쉬와 텍스처를 참조하는 모든 렌더 객체 제거
        renderObjects_.clear();
        playerRenderEntries_.clear();

        // 아레나 맵 메쉬 및 텍스처 핸들 무효화
        arenaMapMeshHandle_ = {};
        arenaMapBaseColorTextureHandle_ = {};
        arenaMapNormalMapTextureHandle_ = {};

        // 플레이어 메쉬 및 텍스처 핸들 무효화
        playerMeshHandle_ = {};
        flamePlayerTextureSet_ = {};
        frostPlayerTextureSet_ = {};

        // 렌더러보다 먼저 GPU 메쉬와 텍스처 소유권 해제
        meshRepository_.Clear();
        textureRepository_.Clear();

        // 네트워크 UI 자원 해제
        networkUiRenderer_.Shutdown();

        // 게임 HUD가 참조하는 백 버퍼 자원 해제
        gameHudRenderer_.Shutdown();

        // 메쉬 제거 후 렌더러 관련 자원 해제
        renderer_.Shutdown();

        // Win32 플랫폼 윈도우 제거
        window_.Destroy();

        // 종료된 연결의 플레이어 식별 정보 및 월드 상태 초기화
        clientGameState_.Reset();

        // 종료된 연결의 월드 상태 스냅샷 히스토리 초기화
        worldStateSnapshotHistory_.clear();

        // 종료된 연결의 스냅샷 보간 구간 구조체 초기화
        worldStateInterpolationSelection_ = {};

        // IO 컨텍스트 중지
        ioContext_.stop();
    }

    void ClientApplication::RequestExit(const ClientExitCode exitCode) noexcept
    {
        // 이미 종료가 요청된 경우 최초 종료 코드 유지
        if (!running_)
        {
            return;
        }

        // 종료 코드 설정
        exitCode_ = exitCode;

        // 애플리케이션 실행 루프 중지
        running_ = false;
    }

    void ClientApplication::HandleConnected(const boost::asio::ip::tcp::endpoint& endpoint)
    {
        // 서버 연결 성공 메시지 출력
        std::cout
            << "[NetworkClient] Connected: endpoint="
            << endpoint.address().to_string()
            << ':' << endpoint.port()
            << '\n';
    }

    void ClientApplication::HandleConnectionFailed(const boost::system::error_code& error)
    {
        // 실패한 연결 시도의 게임 상태 초기화
        clientGameState_.Reset();

        // 실패한 연결 시도의 월드 상태 스냅샷 히스토리 초기화
        worldStateSnapshotHistory_.clear();

        // 실패한 연결의 스냅샷 보간 구간 구조체 초기화
        worldStateInterpolationSelection_ = {};

        // 서버 연결 실패 메시지 출력
        std::cerr
            << "[NetworkClient] Connection failed: "
            << error.message()
            << '\n';

        RequestExit(ClientExitCode::ConnectionFailed);
    }

    void ClientApplication::HandleDisconnected(const boost::system::error_code& error)
    {
        // 종료된 연결의 게임 상태 초기화
        clientGameState_.Reset();

        // 종료된 연결의 월드 상태 스냅샷 히스토리 초기화
        worldStateSnapshotHistory_.clear();

        // 종료된 연결의 스냅샷 보간 구간 구조체 초기화
        worldStateInterpolationSelection_ = {};

        // 서버가 연결을 정상적으로 종료한 경우
        if (error == boost::asio::error::eof)
        {
            std::cout << "[NetworkClient] Server disconnected." << '\n';

            return;
        }

        // 오류가 발생하여 종료된 경우
        else
        {
            std::cerr
                << "[NetworkClient] Connection terminated: "
                << error.message()
                << '\n';
        }
        
        RequestExit(ClientExitCode::ConnectionLost);
    }

    void ClientApplication::HandlePlayerIdentity(const cna::network::PlayerIdentityPayload& identity)
    {
        // 서버가 할당한 로컬 플레이어 식별 정보를 게임 상태 계층에 적용
        if (!clientGameState_.ApplyPlayerIdentity(identity))
        {
            std::cerr
                << "[GameClient] PlayerIdentity rejected"
                << ": roomId=" << identity.roomId
                << ", playerId=" << identity.playerId
                << '\n';

            return;
        }

        // 새 식별 정보에 이전 연결의 월드 상태 스냅샷 히스토리가 남지 않도록 초기화
        worldStateSnapshotHistory_.clear();

        // 이전 연결의 스냅샷 보간 구간 구조체 초기화
        worldStateInterpolationSelection_ = {};

        // 새로 할당받은 플레이어를 기준으로 마지막 입력 송신 상태 초기화
        lastSentPlayerInput_ = {};

        // 게임 상태 계층에 저장된 Room ID 조회
        const std::optional<cna::RoomId> roomId = clientGameState_.GetRoomId();
        // 게임 상태 계층에 저장된 로컬 Player ID 조회
        const std::optional<cna::PlayerId> localPlayerId = clientGameState_.GetLocalPlayerId();

        // 식별 정보 적용 후 조회할 수 없는 경우
        if (!roomId || !localPlayerId)
        {
            std::cerr << "[GameClient] PlayerIdentity unavailable after apply" << '\n';

            return;
        }

        std::cout
            << "[GameClient] PlayerIdentity received"
            << ": roomId=" << *roomId
            << ", playerId=" << *localPlayerId
            << '\n';
    }

    void ClientApplication::HandleWorldStateSnapshot(const cna::network::WorldStateSnapshot& snapshot)
    {
        // 서버에서 받은 월드 상태 스냅샷을 게임 상태 계층에 적용
        if (!clientGameState_.ApplyWorldStateSnapshot(snapshot))
        {
            std::cerr
                << "[GameClient] WorldStateSnapshot rejected"
                << ": serverTick=" << snapshot.serverTick
                << ", roomId=" << snapshot.roomId
                << '\n';

            return;
        }

        // 게임 상태 계층에 저장된 최신 월드 상태 조회
        const cna::network::WorldStateSnapshot* worldState = clientGameState_.GetWorldState();

        // 월드 상태가 적용되지 않은 경우
        if (!worldState)
        {
            return;
        }

        // 적용된 월드 상태와 현재 스냅샷 수신 시각을 히스토리에 추가
        worldStateSnapshotHistory_.push_back
        (
            BufferedWorldStateSnapshot
            {
                *worldState,
                std::chrono::steady_clock::now()
            }
        );

        // 최대 보관 개수를 초과한 경우 가장 오래된 월드 상태 스냅샷 제거
        if (worldStateSnapshotHistory_.size() > MaxWorldStateSnapshotHistorySize)
        {
            worldStateSnapshotHistory_.pop_front();
        }

        // 최신 월드 상태를 기준으로 플레이어 렌더 엔트리 목록 갱신
        SynchronizePlayerRenderObjects(*worldState);

#ifndef NDEBUG
        std::cout
            << "[GameClient] WorldStateSnapshot received"
            << ": serverTick=" << worldState->serverTick
            << ", roomId=" << worldState->roomId
            << ", playerCount=" << worldState->players.size()
            << '\n';
#endif
    }

    void ClientApplication::HandleWindowResized(std::uint32_t clientWidth, std::uint32_t clientHeight) noexcept
    {
        // 이미 종료가 요청된 경우 크기 변경 이벤트 무시
        if (!running_)
        {
            return;
        }

        // 스왑 체인 크기 변경 전에 기존 백 버퍼를 참조하는 HUD 자원 해제
        gameHudRenderer_.PrepareForResize();

        // 변경된 클라이언트 영역 크기에 맞춰 그래픽 자원 재구성
        if (!renderer_.Resize(clientWidth, clientHeight))
        {
            std::cerr
                << "[GameClient] Failed to resize DirectX 11 renderer"
                << ": width=" << clientWidth
                << ", height=" << clientHeight
                << '\n';

            RequestExit(ClientExitCode::RenderingFailed);

            return;
        }

        // 변경된 스왑 체인 백 버퍼를 기반으로 HUD 렌더링 자원 재생성
        if (!gameHudRenderer_.RestoreAfterResize())
        {
            std::cerr
                << "[GameClient] Failed to resize game HUD renderer"
                << ": width=" << clientWidth
                << ", height=" << clientHeight
                << '\n';

            RequestExit(ClientExitCode::RenderingFailed);
        }
    }

    cna::network::PlayerInputPayload ClientApplication::CollectPlayerInput() const noexcept
    {
        cna::network::PlayerInputPayload input;

        // GameClient 윈도우가 현재 활성 윈도우가 아닌 경우 중립 입력 반환
        if (GetForegroundWindow() != window_.GetHandle())
        {
            return input;
        }

        // W 키가 눌린 경우 +Y 양의 방향 입력 적용
        if ((GetAsyncKeyState('W') & 0x8000) != 0)
        {
            input.moveY += cna::network::MaxPlayerInputAxisRawValue;
        }

        // A 키가 눌린 경우 X축 음의 방향 입력 적용
        if ((GetAsyncKeyState('A') & 0x8000) != 0)
        {
            input.moveX -= cna::network::MaxPlayerInputAxisRawValue;
        }

        // S 키가 눌린 경우 -Y 방향 입력 적용
        if ((GetAsyncKeyState('S') & 0x8000) != 0)
        {
            input.moveY -= cna::network::MaxPlayerInputAxisRawValue;
        }

        // D 키가 눌린 경우 X축 양의 방향 입력 적용
        if ((GetAsyncKeyState('D') & 0x8000) != 0)
        {
            input.moveX += cna::network::MaxPlayerInputAxisRawValue;
        }

        // Space 키가 눌린 경우 Dash 입력 적용
        if ((GetAsyncKeyState(VK_SPACE) & 0x8000) != 0)
        {
            input.dash = true;
        }

        return input;
    }

    void ClientApplication::Update()
    {
        // 현재 서버와 연결된 경우 주기적으로 RTT 측정
        if (networkClient_->IsConnected())
        {
            const auto currentTime = std::chrono::steady_clock::now();

            if (currentTime - lastRttProbeSentAt_ >= RttProbeInterval)
            {
                // Ping 전송에 성공한 경우 마지막 측정 요청 시각 갱신
                if (networkClient_->SendPing())
                {
                    lastRttProbeSentAt_ = currentTime;
                }
            }
        }

        // 아직 Room 입장이 승인되지 않은 경우 게임 상태 처리 중단
        if (!clientGameState_.HasPlayerIdentity())
        {
            return;
        }

        // 렌더 시점을 기준으로 월드 상태 스냅샷 보간 구간 계산
        UpdateWorldStateInterpolationSelection();

        // 계산된 보간 구간을 기반으로 플레이어 위치와 회전 보간 및 갱신
        ApplyInterpolatedPlayerStates();

        // 게임 상태 계층에 저장된 최신 월드 상태 조회
        const cna::network::WorldStateSnapshot* worldState = clientGameState_.GetWorldState();

        // 최신 월드 상태가 존재하지 않거나 게임 진행 중이 아닌 경우 플레이어 입력을 전송하지 않음
        if (!worldState || worldState->gamePlayState != cna::GamePlayState::Playing)
        {
            return;
        }

        // 현재 키보드 상태를 플레이어 이동 입력으로 구성
        currentPlayerInput_ = CollectPlayerInput();

        // 현재 입력이 마지막으로 서버에 전송한 입력과 동일한 경우 추가로 전송하지 않음
        if (currentPlayerInput_.moveX == lastSentPlayerInput_.moveX &&
            currentPlayerInput_.moveY == lastSentPlayerInput_.moveY &&
            currentPlayerInput_.moveZ == lastSentPlayerInput_.moveZ &&
            currentPlayerInput_.dash == lastSentPlayerInput_.dash
        )
        {
            return;
        }

        // 변경된 플레이어 입력을 서버 송신 큐에 등록
        if (!networkClient_->SendPlayerInput(currentPlayerInput_))
        {
            return;
        }

        // 송신 큐 등록에 성공한 경우 마지막 전송 입력 갱신
        lastSentPlayerInput_ = currentPlayerInput_;
    }

    bool ClientApplication::Render()
    {
        // 백 버퍼를 단색 배경으로 초기화
        if (!renderer_.BeginFrame(0.0314f, 0.0471f, 0.0706f, 1.0f))
        {
            std::cerr << "[GameClient] Failed to clear backbuffer" << '\n';

            RequestExit(ClientExitCode::RenderingFailed);

            return false;
        }

        // 서버에서 Room 입장이 승인되어 로컬 플레이어 식별 정보를 받은 경우 게임 월드 출력
        if (clientGameState_.HasPlayerIdentity())
        {
            // 등록된 일반 렌더 객체를 순회하며 화면에 출력
            for (const RenderObject& renderObject : renderObjects_)
            {
                if (!DrawRenderObject(renderObject))
                {
                    return false;
                }
            }

            // 등록된 플레이어 렌더 객체를 순회하며 화면에 출력
            for (const PlayerRenderEntry& playerRenderEntry : playerRenderEntries_)
            {
                if (!DrawRenderObject(playerRenderEntry.renderObject))
                {
                    return false;
                }
            }

            // 게임 상태 계층에 저장된 최신 월드 상태 조회
            const cna::network::WorldStateSnapshot* worldState = clientGameState_.GetWorldState();

            // 최신 월드 상태가 존재하는 경우
            if (worldState)
            {
                // 플레이어 대기 상태인 경우
                if (worldState->gamePlayState == cna::GamePlayState::Waiting)
                {
                    // 플레이어 대기 상태 HUD 출력
                    if (!DrawWaitingHud())
                    {
                        return false;
                    }
                }

                // 게임이 진행 중이거나 종료된 경우
                else
                {
                    // 게임 상태 계층에 저장된 로컬 Player ID 조회
                    const auto localPlayerId = clientGameState_.GetLocalPlayerId();

                    // 로컬 Player ID가 존재하는 경우
                    if (localPlayerId)
                    {
                        // 최신 월드 상태에서 로컬 플레이어 상태 검색
                        for (const cna::network::PlayerStateSnapshot& playerState : worldState->players)
                        {
                            if (playerState.playerId != *localPlayerId)
                            {
                                continue;
                            }

                            // 게임이 진행 중인 경우
                            if (worldState->gamePlayState == cna::GamePlayState::Playing)
                            {
                                // 현재 공격 진영과 로컬 플레이어 진영을 비교하여 공격 여부 확인
                                const bool isLocalPlayerAttacking = playerState.side == worldState->attackingSide;

                                // 현재 게임 진행 상태를 HUD로 출력
                                if (!DrawGameHud(*worldState, isLocalPlayerAttacking))
                                {
                                    return false;
                                }
                            }

                            // 게임이 종료된 경우
                            else if (worldState->gamePlayState == cna::GamePlayState::Finished)
                            {
                                // 최종 게임 결과를 HUD로 출력
                                if (!DrawGameResultHud(*worldState, playerState.side))
                                {
                                    return false;
                                }
                            }

                            break;
                        }
                    }
                }
            }
        }

        // 네트워크 모니터 UI에 전달할 현재 상태 정보 구성
        NetworkUiData networkUiData;

        if (networkClient_)
        {
            networkUiData.connectionState = GetConnectionStateText(networkClient_->GetConnectionState());
            networkUiData.rttMilliseconds = networkClient_->GetLatestRttMilliseconds();

            // 최근 네트워크 메시지 기록 조회
            const auto& packetLog = networkClient_->GetPacketLog();

            // UI에 표시할 최근 메시지의 시작 위치 계산
            const std::size_t packetLogStartIndex = packetLog.size() > networkUiData.packetLog.size() ? packetLog.size() - networkUiData.packetLog.size() : 0;

            // 네트워크 메시지 기록을 UI 출력 데이터로 변환
            for (std::size_t index = packetLogStartIndex; index < packetLog.size(); ++index)
            {
                const NetworkClient::PacketLogEntry& packet = packetLog[index];

                NetworkUiPacketLogEntry& uiPacket = networkUiData.packetLog[networkUiData.packetLogSize];

                uiPacket.direction =
                    packet.direction == NetworkClient::PacketLogDirection::Send
                    ? NetworkUiPacketDirection::Send
                    : NetworkUiPacketDirection::Receive;

                uiPacket.messageType = packet.messageType;

                uiPacket.payloadSize = packet.payloadSize;

                ++networkUiData.packetLogSize;
            }
        }

        // 현재 Room 및 로컬 Player 식별 정보 저장
        networkUiData.roomId = clientGameState_.GetRoomId();
        networkUiData.playerId = clientGameState_.GetLocalPlayerId();

        // 마지막으로 적용된 서버 Tick 저장
        networkUiData.latestServerTick = clientGameState_.GetLatestServerTick();

        // 현재 월드 상태 스냅샷 히스토리 정보 저장
        networkUiData.snapshotHistorySize = worldStateSnapshotHistory_.size();
        networkUiData.snapshotHistoryCapacity = MaxWorldStateSnapshotHistorySize;

        // 게임 상태 계층에 저장된 최신 월드 상태 조회
        const cna::network::WorldStateSnapshot* networkUiWorldState = clientGameState_.GetWorldState();

        if (networkUiWorldState)
        {
            // 현재 게임 진행 상태 저장
            networkUiData.gamePlayState = networkUiWorldState->gamePlayState;

            // 현재 공격 진영 저장
            networkUiData.attackingSide = networkUiWorldState->attackingSide;

            // 현재 진영별 점수 저장
            networkUiData.flameScore = networkUiWorldState->flameScore;
            networkUiData.frostScore = networkUiWorldState->frostScore;
        }

        // 네트워크 UI 렌더링 시작
        if (!networkUiRenderer_.BeginFrame())
        {
            std::cerr << "[GameClient] Failed to begin network UI frame" << '\n';

            RequestExit(ClientExitCode::RenderingFailed);

            return false;
        }

        // 네트워크 상태 확인을 위한 UI 창 출력
        networkUiRenderer_.DrawNetworkWindow(networkUiData);

        // Direct2D HUD 출력 이후 DirectX 11 렌더 타겟 다시 바인딩
        renderer_.BindRenderTargets();

        // 네트워크 UI 렌더링 종료
        if (!networkUiRenderer_.EndFrame())
        {
            std::cerr << "[GameClient] Failed to render network UI" << '\n';

            RequestExit(ClientExitCode::RenderingFailed);

            return false;
        }

        // 백 버퍼와 프론트 버퍼를 교체하여 화면에 출력
        if (!renderer_.EndFrame())
        {
            std::cerr << "[GameClient] Failed to present swapchain" << '\n';

            RequestExit(ClientExitCode::RenderingFailed);

            return false;
        }

        return true;
    }
}