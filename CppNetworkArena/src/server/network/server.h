#pragma once

#include "../game/room_manager.h"

#include "session_manager.h"

#include <NetworkTypes.h>

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/steady_timer.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>
#include <network/messages/payloads/player_input_message.h>

namespace cna::server
{
    class Session;

    // 비동기 TCP 서버 클래스
    class Server final
    {
    public:
        // io_context 및 port를 인자로 받는 생성자
        Server(boost::asio::io_context& ioContext, std::uint16_t port);

        // 서버 종료 시 활성 상태의 연결을 정리하기 위한 소멸자
        ~Server();

        // 복사 생성자 및 복사 대입 연산자 삭제
        Server(const Server&) = delete;
        Server& operator=(const Server&) = delete;

        // 이동 생성자 및 이동 대입 연산자 삭제
        Server(Server&&) = delete;
        Server& operator=(Server&&) = delete;

        // 비동기 TCP 접속 처리 로직을 시작하기 위한 함수
        void Start();

        // 서버 종료 요청을 처리하는 함수
        void Stop();

    private:
        using Tcp = boost::asio::ip::tcp;

        // 다음 클라이언트 연결을 비동기적으로 수락 후 대기하는 함수
        void AcceptNext();

        // 클라이언트 연결 수락 완료 시 호출되는 핸들러 함수
        void HandleAccept(const boost::system::error_code& error, Tcp::socket socket);

        // 신규 세션의 플레이어를 입장 가능한 Room에 입장시키는 함수
        bool EnterRoom(const std::shared_ptr<Session>& session);

        // 종료된 세션에 해당하는 플레이어를 소속 Room에서 퇴장시키는 함수
        void LeaveRoom(SessionId sessionId);

        // Room의 플레이어 수에 따라 대기열을 갱신하거나 빈 Room을 제거하는 함수
        void RefreshRoom(const Room& room);

        // 세션이 수신한 플레이어 입력을 전달받는 함수
        void HandlePlayerInput(SessionId sessionId, const cna::network::PlayerInputPayload& input);

        // 서버 Tick 루프를 시작하는 함수
        void StartTickLoop();

        // 다음 서버 Tick 실행을 예약하는 함수
        void ScheduleNextTick();

        // 서버 Tick 타이머 완료 시 호출되는 함수
        void HandleTick(const boost::system::error_code& error);

        // 현재 관리 중인 모든 Room의 게임 상태를 갱신하는 함수
        void TickRooms(float deltaSeconds);

        // 네트워크 수신을 담당하는 비동기 Acceptor 객체
        Tcp::acceptor acceptor_;

        // 서버 게임 Tick을 일정 간격으로 실행하기 위한 타이머
        boost::asio::steady_timer tickTimer_;

        // 마지막 서버 Tick이 실행된 시간
        std::chrono::steady_clock::time_point lastTickTime_;

        // 마지막으로 실행된 서버 게임 시뮬레이션 Tick
        cna::ServerTick serverTick_ = 0;

        // 활성 클라이언트 세션 관리자
        SessionManager sessionManager_;

        // 서버에서 사용할 Room 관리자 객체
        RoomManager roomManager_;

        // 현재 서버 Tick에서 갱신할 Room의 ID 목록
        std::vector<cna::RoomId> tickRoomIds_;

        // Room의 게임 상태 스냅샷을 직렬화하기 위한 재사용 버퍼
        std::vector<std::byte> snapshotPayload_;

        // 서버 종료 요청이 처리되었는지 나타내는 상태 값
        bool stopped_ = false;
    };
}