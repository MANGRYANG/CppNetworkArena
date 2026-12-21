#include "server.h"

#include "../game/room.h"

#include "session.h"

#include <network/messages/payloads/player_identity_message.h>
#include <network/messages/payloads/world_state_snapshot_message.h>

#include <boost/asio/error.hpp>
#include <boost/asio/socket_base.hpp>

#include <array>
#include <chrono>
#include <cstddef>
#include <iostream>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace
{
    // 서버 게임 시뮬레이션을 실행할 기본 Tick 간격
    constexpr std::chrono::milliseconds ServerTickInterval(16);

    // 서버 지연이나 디버깅 중단 이후 한 번에 과도한 시간만큼 시뮬레이션되는 것을 방지하기 위한 최대 delta 시간
    constexpr float MaxServerTickDeltaSeconds = 0.25f;
}

namespace cna::server
{
    Server::Server(boost::asio::io_context& ioContext, const std::uint16_t port) : acceptor_(ioContext), tickTimer_(ioContext)
    {
        // port를 통해 들어오는 모든 IPv4 인터페이스의 연결을 수락
        const Tcp::endpoint endpoint(Tcp::v4(), port);

        // OS에 소켓 생성 시스템 콜 전달
        acceptor_.open(endpoint.protocol());
        // TIME_WAIT 상태인 경우에도 port에 바인딩 가능하도록 설정
        acceptor_.set_option(Tcp::acceptor::reuse_address(true));
        // 소켓에 Endpoint 바인딩
        acceptor_.bind(endpoint);
        // 소켓을 리스닝 소켓으로 전환
        acceptor_.listen(boost::asio::socket_base::max_listen_connections);
    }

    Server::~Server()
    {
        // 서버 객체 소멸 시 남아있는 자원 정리
        Stop();
    }

    void Server::Start()
    {
        // 이미 종료 처리된 서버는 시작하지 않음
        if (stopped_)
        {
            return;
        }

        // 현재 바인딩된 엔드포인트 정보 출력
        const Tcp::endpoint localEndpoint = acceptor_.local_endpoint();

        std::cout << "Listening on " << localEndpoint.address().to_string()
            << ':' << localEndpoint.port() << '\n';

        // 서버 게임 Tick 루프 시작
        StartTickLoop();

        // 클라이언트 접속 대기 로직 호출
        AcceptNext();
    }

    void Server::AcceptNext()
    {
        // 이미 서버가 종료되었거나 리스닝 소켓이 닫힌 경우
        if (stopped_ || !acceptor_.is_open())
        {
            return;
        }

        // 클라이언트 접속 시 익명 람다 함수 콜백
        acceptor_.async_accept
        (
            [this](const boost::system::error_code& error, Tcp::socket socket)
            {
                // 클라이언트 연결 검증 및 처리
                HandleAccept(error, std::move(socket));
            }
        );
    }

    void Server::HandleAccept(const boost::system::error_code& error, Tcp::socket socket)
    {
        // 이미 서버가 종료된 경우
        if (stopped_)
        {
            return;
        }

        // 클라이언트 연결에 성공한 경우
        if (!error)
        {
            // 접속된 소켓을 기반으로 세션을 생성하고 활성 세션 목록에 등록
            const std::shared_ptr<Session> session = 
                sessionManager_.CreateSession
                (
                    std::move(socket),
                    [this](const SessionId closedSessionId)
                    {
                        // 종료된 세션에 해당하는 플레이어를 소속 Room에서 퇴장 처리
                        LeaveRoom(closedSessionId);
                    },
                    [this](const SessionId sessionId, const cna::network::PlayerInputPayload& input)
                    {
                        // 세션이 수신한 플레이어 입력을 서버로 전달
                        HandlePlayerInput(sessionId, input);
                    }
                );

            if (session)
            {
                // 생성된 세션을 기반으로 하는 플레이어를 Room에 입장시키는 데 성공한 경우
                if (EnterRoom(session))
                {
                    // 클라이언트 연결 처리 시작
                    session->Start();
                }
                else
                {
                    // 기본 Room에 입장 실패한 경우 게임에 참여할 수 없으므로 종료 처리
                    session->Stop();
                }
            }
        }

        // 클라이언트 연결에 실패한 경우
        else if (error != boost::asio::error::operation_aborted)
        {
            // 에러 메시지 출력
            std::cerr << "Accept failed: " << error.message() << '\n';
        }

        // 리스닝 소켓이 열려 있는 경우
        if (acceptor_.is_open())
        {
            // 클라이언트 접속 대기 로직 호출
            AcceptNext();
        }
    }

    bool Server::EnterRoom(const std::shared_ptr<Session>& session)
    {
        // 유효하지 않은 세션인 경우 실패 처리
        if (!session)
        {
            return false;
        }

        const SessionId sessionId = session->GetId();

        // 유효하지 않은 세션 ID이거나 이미 소속 Room이 존재하는 경우
        if (sessionId == 0 || roomManager_.FindRoomBySession(sessionId))
        {
            return false;
        }

        // 입장 대기열에서 신규 플레이어를 배정할 Room 조회
        std::shared_ptr<Room> room = roomManager_.FindAvailableRoom();

        // 입장 대기 중인 Room이 없는 경우
        if (!room)
        {
            // 새로운 Room 생성
            room = roomManager_.CreateRoom();

            // Room 생성에 실패한 경우
            if (!room)
            {
                return false;
            }
        }

        // 플레이어가 입장할 Room의 식별 값
        const RoomId roomId = room->GetRoomId();

        // 플레이어를 등록하고 서버가 발급한 플레이어 ID 획득
        const std::optional<cna::PlayerId> playerId = room->Enter(session);

        // 플레이어 등록 또는 플레이어 ID 발급에 실패한 경우
        if (!playerId)
        {
            RefreshRoom(*room);
            return false;
        }

        // 세션과 소속 Room 간의 매핑 등록
        if (!roomManager_.RegisterSessionRoom(sessionId, roomId))
        {
            // 매핑 등록에 실패한 경우 플레이어 퇴장 처리
            room->Leave(sessionId);

            // 변경된 Room 상태 반영
            RefreshRoom(*room);

            return false;
        }

        // 플레이어 식별 정보 구성
        const cna::network::PlayerIdentityPayload identity
        {
            roomId,
            *playerId
        };

        std::array<std::byte, cna::network::PlayerIdentityPayloadSize> identityPayload{};

        // 등록된 플레이어의 식별 정보를 클라이언트에 전송하기 위해 직렬화
        if (!cna::network::EncodePlayerIdentityPayload(identity, identityPayload))
        {
            // 직렬화에 실패한 경우 플레이어 퇴장 처리
            LeaveRoom(sessionId);

            return false;
        }

        // 플레이어 식별 정보 전송
        if (!session->Send(cna::network::MessageType::PlayerIdentity, identityPayload))
        {
            // 통지에 실패한 경우 플레이어 퇴장 처리
            LeaveRoom(sessionId);

            return false;
        }

        // 플레이어 입장에 따른 입장 대기열 상태 갱신
        roomManager_.UpdateWaitingRoom(roomId);

        return true;
    }

    void Server::LeaveRoom(const SessionId sessionId)
    {
        // 연결이 종료된 세션의 소속 Room 조회
        const auto room = roomManager_.FindRoomBySession(sessionId);

        // 해당 세션의 소속 Room이 없는 경우
        if (!room)
        {
            return;
        }

        // 세션에 해당하는 플레이어 퇴장 처리
        room->Leave(sessionId);

        // 세션 소속 정보 제거
        roomManager_.UnregisterSessionRoom(sessionId);

        // 변경된 Room 상태 반영
        RefreshRoom(*room);
    }

    void Server::RefreshRoom(const Room& room)
    {
        const RoomId roomId = room.GetRoomId();

        // Room에 남아 있는 플레이어가 없는 경우
        if (room.GetPlayerCount() == 0)
        {
            // 빈 Room 및 관련 관리 정보 제거
            roomManager_.RemoveRoom(roomId);
            return;
        }

        // 현재 플레이어 수에 따라 입장 대기열 갱신
        roomManager_.UpdateWaitingRoom(roomId);
    }

    void Server::HandlePlayerInput(SessionId sessionId, const cna::network::PlayerInputPayload& input)
    {
        // 플레이어 입력을 전송한 세션의 소속 Room 조회
        const std::shared_ptr<Room> room = roomManager_.FindRoomBySession(sessionId);

        // 해당 세션이 소속한 Room 조회에 실패한 경우
        if (!room)
        {
            return;
        }

        // 해당 Room에 플레이어 입력 적용
        if (!room->ApplyPlayerInput(sessionId, input))
        {
            std::cerr
                << "[Server] Failed to apply PlayerInput: roomId=" << room->GetRoomId()
                << ", sessionId=" << sessionId
                << '\n';
        }
    }

    void Server::StartTickLoop()
    {
        // 서버가 종료된 상태이면 Tick 루프를 시작하지 않음
        if (stopped_)
        {
            return;
        }

        // 첫 Tick의 deltaSeconds 계산 기준 시간 저장
        lastTickTime_ = std::chrono::steady_clock::now();

        // 다음 서버 Tick 예약
        ScheduleNextTick();
    }

    void Server::ScheduleNextTick()
    {
        // 서버가 종료된 상태이면 다음 서버 Tick을 예약하지 않음
        if (stopped_)
        {
            return;
        }

        // 지정된 서버 Tick 간격 이후 타이머가 완료되도록 설정
        tickTimer_.expires_after(ServerTickInterval);

        // 타이머 완료 시 서버 Tick 처리 함수 호출
        tickTimer_.async_wait
        (
            [this](const boost::system::error_code& error)
            {
                HandleTick(error);
            }
        );
    }

    void Server::HandleTick(const boost::system::error_code& error)
    {
        // 서버가 종료된 경우 Tick을 처리하지 않음
        if (stopped_)
        {
            return;
        }

        // Stop() 단계에서 타이머가 취소된 경우 정상 종료 흐름으로 처리
        if (error == boost::asio::error::operation_aborted)
        {
            return;
        }

        // 타이머 처리 중 에러가 발생한 경우 로그 메시지 출력 후 Tick 루프 중단
        if (error)
        {
            std::cerr << "[Server] Tick timer failed: " << error.message() << '\n';

            return;
        }

        const auto currentTickTime = std::chrono::steady_clock::now();

        // 이전 Tick 이후 실제로 흐른 시간 계산
        float deltaSeconds = std::chrono::duration<float>(currentTickTime - lastTickTime_).count();

        // 서버 Tick이 실행된 시간 갱신
        lastTickTime_ = currentTickTime;

        // 과도한 지연이 발생한 경우 한 Tick에서 처리할 최대 시간을 제한
        if (deltaSeconds > MaxServerTickDeltaSeconds)
        {
            deltaSeconds = MaxServerTickDeltaSeconds;
        }

        // 현재 서버 게임 시뮬레이션 Tick 증가
        ++serverTick_;

        // 현재 관리 중인 모든 Room의 게임 상태 갱신
        TickRooms(deltaSeconds);

        // 다음 Tick 예약
        ScheduleNextTick();
    }

    void Server::TickRooms(const float deltaSeconds)
    {
        // 현재 Tick에서 갱신할 Room ID 목록 수집
        roomManager_.CollectRoomIds(tickRoomIds_);

        // 수집된 Room ID 목록 순회
        for (const auto roomId : tickRoomIds_)
        {
            // 현재 갱신할 Room 조회
            const auto room = roomManager_.FindRoom(roomId);

            // 이미 제거된 Room인 경우
            if (!room)
            {
                continue;
            }

            // Room의 게임 상태 갱신
            room->Tick(deltaSeconds);

            // 갱신된 Room의 게임 상태 스냅샷 생성
            const auto snapshot = room->CaptureSnapshot(serverTick_);

            // 게임 상태 스냅샷 직렬화
            if (!cna::network::EncodeWorldStateSnapshotPayload(snapshot, snapshotPayload_))
            {
                std::cerr
                    << "[Server] Failed to encode WorldStateSnapshot"
                    << ": serverTick=" << snapshot.serverTick
                    << ", roomId=" << room->GetRoomId()
                    << '\n';

                // 직렬화에 실패한 경우 해당 Room의 브로드캐스트 로직 생략
                continue;
            }

            // Room에 접속한 플레이어들에게 게임 상태 브로드캐스트
            const Room::BroadcastResult broadcastResult =
                room->Broadcast
                (
                    cna::network::MessageType::WorldStateSnapshot,
                    snapshotPayload_
                );

            // 브로드캐스트 후 만료된 세션에 해당하는 플레이어 퇴장 처리
            for (std::size_t i = 0; i < broadcastResult.expiredSessionCount; ++i)
            {
                LeaveRoom(broadcastResult.expiredSessionIds[i]);
            }

            // 브로드캐스트 후 송신 실패 세션에 해당하는 플레이어 퇴장 처리 및 세션 일괄 종료
            for (std::size_t i = 0; i < broadcastResult.failedSessionCount; ++i)
            {
                broadcastResult.failedSessions[i]->Stop();
            }
        }
    }

    void Server::Stop()
    {
        // 이미 서버 종료 처리된 경우
        if (stopped_)
        {
            return;
        }

        stopped_ = true;

        // 예약된 서버 Tick 타이머를 취소
        tickTimer_.cancel();

        // 리스닝 소켓이 열려 있는 경우 새 연결 수락을 중단
        if (acceptor_.is_open())
        {
            boost::system::error_code closeError;

            acceptor_.close(closeError);

            // 리스닝 소켓 연결 종료 중 에러가 발생한 경우
            if (closeError)
            {
                std::cerr << "Failed to close acceptor: " << closeError.message() << '\n';
            }
        }

        // 현재 활성화된 모든 세션 종료
        sessionManager_.CloseAll();

        // 서버 종료 메시지 출력
        std::cout << "Server stopped" << '\n';
    }
}