#pragma once

#include "game/client_game_state.h"
#include "graphics/d3d11/d3d11_renderer.h"
#include "graphics/mesh/mesh_repository.h"
#include "graphics/render/render_object.h"
#include "graphics/texture/texture_repository.h"
#include "graphics/ui/game_hud_renderer.h"
#include "graphics/ui/network_ui_renderer.h"
#include "network/network_client.h"
#include "platform/win32_window.h"

#include <boost/asio/io_context.hpp>
#include <boost/system/error_code.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <vector>

namespace cna::client
{
    struct ModelTextureData;

    // 클라이언트의 종료 코드 열거형
    enum class ClientExitCode
    {
        Success,                       // 정상 종료
        InitializationFailed,          // 기본 초기화 실패
        WindowCreationFailed,          // Win32 윈도우 생성 실패
        GraphicsInitializationFailed,  // 그래픽 초기화 실패
        UiInitializationFailed,        // UI 초기화 실패
        ResourceLoadingFailed,         // 리소스 로딩 실패
        ConnectionFailed,              // 서버 접속 실패
        ConnectionLost,                // 서버 연결 끊김
        RenderingFailed,               // 렌더링 실패
        UnexpectedError                // 예기치 않은 오류
    };

    // Win32 윈도우, DirectX 11 렌더러, 네트워크 및 게임 상태의 생명 주기를 관리하는 애플리케이션 클래스
    class ClientApplication final
    {
    public:
        explicit ClientApplication(HINSTANCE hInstance);
        ~ClientApplication();

        // 복사 생성자 및 복사 대입 연산자 삭제
        ClientApplication(const ClientApplication&) = delete;
        ClientApplication& operator=(const ClientApplication&) = delete;

        // 이동 생성자 및 이동 대입 연산자 삭제
        ClientApplication(ClientApplication&&) = delete;
        ClientApplication& operator=(ClientApplication&&) = delete;

        // 윈도우, 렌더러 및 네트워크를 초기화하고 애플리케이션 실행 루프를 시작하는 함수
        ClientExitCode Run();

    private:
        // 플레이어 외형에 적용할 기본 색상 및 노멀 텍스처 핸들을 보관하는 구조체
        struct PlayerTextureSet final
        {
            TextureHandle baseColorTextureHandle;
            TextureHandle normalTextureHandle;
        };

        // 플레이어 ID와 해당 플레이어의 렌더 객체를 연결하는 구조체
        struct PlayerRenderEntry final
        {
            cna::PlayerId playerId = 0;
            RenderObject renderObject;
        };

        // 월드 상태 스냅샷과 클라이언트 수신 시각을 함께 보관하는 구조체
        struct BufferedWorldStateSnapshot final
        {
            cna::network::WorldStateSnapshot worldState;
            std::chrono::steady_clock::time_point receivedAt;
        };

        // 렌더 시점에 대한 전후 월드 상태 스냅샷 인덱스 및 보간 계수를 보관하는 구조체
        struct WorldStateInterpolationSelection final
        {
            std::size_t previousSnapshotIndex = 0;
            std::size_t nextSnapshotIndex = 0;
            float alpha = 0.0f;
            bool isValid = false;
        };

        // 애플리케이션에서 사용할 CPU 및 GPU 렌더링 자원을 생성하는 함수
        bool InitializeRenderResources();

        // 서버 플레이어 상태를 기반으로 플레이어 렌더 객체를 생성하는 함수
        RenderObject CreatePlayerRenderObject(const cna::network::PlayerStateSnapshot& playerState) const;

        // 월드 상태 스냅샷의 플레이어 목록과 플레이어 렌더 객체 목록을 동기화하는 함수
        void SynchronizePlayerRenderObjects(const cna::network::WorldStateSnapshot& worldState);

        // 렌더 시점을 기준으로 보간에 사용할 월드 상태 스냅샷 구간을 계산하는 함수
        void UpdateWorldStateInterpolationSelection() noexcept;

        // 현재 보간 구간을 기준으로 플레이어 렌더 객체의 위치 및 회전을 갱신하는 함수
        void ApplyInterpolatedPlayerStates() noexcept;

        // CPU 메쉬 데이터로 GPU 메쉬를 생성하고 메쉬 저장소에 등록하는 함수
        MeshHandle CreateMeshResource(const MeshData& meshData);

        // CPU 모델 텍스처 데이터로 GPU 텍스처를 생성하고 텍스처 저장소에 등록하는 함수
        TextureHandle CreateTextureResource(const ModelTextureData& textureData);

        // 이미지 파일 경로를 기반으로 GPU 텍스처를 생성하고 텍스처 저장소에 등록하는 함수
        TextureHandle CreateTextureResource(const std::filesystem::path& textureFilePath);

        // 렌더 객체가 참조하는 GPU 리소스와 객체별 변환 정보를 사용하여 화면에 출력하는 함수
        bool DrawRenderObject(const RenderObject& renderObject);

        // 플레이어 대기 상태를 HUD로 출력하는 함수
        bool DrawWaitingHud();

        // 현재 게임 진행 상태를 HUD로 출력하는 함수
        bool DrawGameHud(const cna::network::WorldStateSnapshot& worldState, const bool isLocalPlayerAttacking);

        // 게임 결과를 HUD로 출력하는 함수
        bool DrawGameResultHud(const cna::network::WorldStateSnapshot& worldState, cna::PlayerSide localPlayerSide);

        // 비동기 서버 연결을 시작하는 함수
        bool StartConnection();

        // 대기 중인 네트워크 완료 이벤트를 현재 스레드에서 처리하는 함수
        void ProcessNetworkEvents();

        // 애플리케이션이 소유한 자원을 정리하는 함수
        void Shutdown() noexcept;

        // 종료 코드를 설정하고 애플리케이션 실행 루프 종료를 요청하는 함수
        void RequestExit(ClientExitCode exitCode) noexcept;

        // 서버 연결 완료 이벤트를 처리하는 함수
        void HandleConnected(const boost::asio::ip::tcp::endpoint& endpoint);

        // 서버 연결 실패 이벤트를 처리하는 함수
        void HandleConnectionFailed(const boost::system::error_code& error);

        // 서버 연결 종료 이벤트를 처리하는 함수
        void HandleDisconnected(const boost::system::error_code& error);

        // 플레이어 식별 정보 수신 이벤트를 처리하는 함수
        void HandlePlayerIdentity(const cna::network::PlayerIdentityPayload& identity);

        // 월드 상태 스냅샷 수신 이벤트를 처리하는 함수
        void HandleWorldStateSnapshot(const cna::network::WorldStateSnapshot& snapshot);

        // 클라이언트 영역 크기 변경 이벤트를 처리하는 함수
        void HandleWindowResized(std::uint32_t clientWidth, std::uint32_t clientHeight) noexcept;

        // 현재 키보드 상태를 수집하여 플레이어 이동 입력을 구성하는 함수
        cna::network::PlayerInputPayload CollectPlayerInput() const noexcept;

        // 애플리케이션 내부 데이터 및 상태를 갱신하는 함수
        void Update();

        // 애플리케이션 화면을 렌더링하는 함수
        bool Render();

        // 비동기 네트워크 작업을 실행하는 IO 컨텍스트
        boost::asio::io_context ioContext_;

        // 비동기 통신 중 댕글링 포인터를 방지하기 위한 네트워크 클라이언트
        std::shared_ptr<NetworkClient> networkClient_;

        // 마지막 RTT 측정 Ping을 전송한 시각
        std::chrono::steady_clock::time_point lastRttProbeSentAt_;

        // 서버에서 수신한 현재 클라이언트 게임 상태
        ClientGameState clientGameState_;

        // 월드 상태 스냅샷을 수신 순서대로 보관하는 목록
        std::deque<BufferedWorldStateSnapshot> worldStateSnapshotHistory_;

        // 현재 프레임에서 사용할 월드 상태 스냅샷 보간 구간
        WorldStateInterpolationSelection worldStateInterpolationSelection_;

        // 현재 프레임에서 수집한 플레이어 이동 입력
        cna::network::PlayerInputPayload currentPlayerInput_;

        // 서버에 마지막으로 전송한 플레이어 이동 입력
        cna::network::PlayerInputPayload lastSentPlayerInput_;

        // GameClient가 표시하는 Win32 플랫폼 윈도우
        Win32Window window_;

        // DirectX 11 렌더러
        D3D11Renderer renderer_;

        // 게임 HUD를 출력하는 2D UI 렌더러
        GameHudRenderer gameHudRenderer_;

        // 네트워크 상태 및 패킷 정보를 시각화하는 UI 렌더러
        NetworkUiRenderer networkUiRenderer_;

        // 렌더링할 메쉬를 보관하는 메쉬 저장소
        MeshRepository meshRepository_;

        // 렌더링할 텍스처의 GPU 리소스를 보관하는 텍스처 저장소
        TextureRepository textureRepository_;

        // 아레나 맵 FBX 모델이 사용하는 메쉬 핸들
        MeshHandle arenaMapMeshHandle_;

        // 모든 플레이어 렌더 객체가 공용으로 사용하는 플레이어 메쉬 핸들
        MeshHandle playerMeshHandle_;

        // 아레나 맵 FBX 모델이 사용하는 기본 색상 텍스처 핸들
        TextureHandle arenaMapBaseColorTextureHandle_;

        // 아레나 맵 FBX 모델이 사용하는 노멀 맵 텍스처 핸들
        TextureHandle arenaMapNormalMapTextureHandle_;

        // 화염 측 플레이어가 사용하는 텍스처 리소스
        PlayerTextureSet flamePlayerTextureSet_;

        // 서리 측 플레이어가 사용하는 텍스처 리소스
        PlayerTextureSet frostPlayerTextureSet_;

        // 화면에 출력할 일반 렌더 객체들을 보관하는 목록
        std::vector<RenderObject> renderObjects_;

        // 플레이어 렌더 엔트리를 보관하는 목록
        std::vector<PlayerRenderEntry> playerRenderEntries_;

        // 애플리케이션 루프의 상태 플래그
        bool running_ = false;

        // 클라이언트 종료 코드
        ClientExitCode exitCode_ = ClientExitCode::Success;
    };
}