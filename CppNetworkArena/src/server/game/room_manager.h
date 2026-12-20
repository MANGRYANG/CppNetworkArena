#pragma once

#include "network/session_types.h"

#include <NetworkTypes.h>

#include <cstddef>
#include <deque>
#include <memory>
#include <unordered_map>
#include <vector>

namespace cna::server
{
    class Room;

    // 서버에서 생성된 Room 객체들을 관리하는 모듈
    class RoomManager final
    {
    public:
        RoomManager() = default;

        // 복사 생성자 및 복사 대입 연산자 삭제
        RoomManager(const RoomManager&) = delete;
        RoomManager& operator=(const RoomManager&) = delete;

        // 이동 생성자 및 이동 대입 연산자 삭제
        RoomManager(RoomManager&&) = delete;
        RoomManager& operator=(RoomManager&&) = delete;

        // 새로운 Room을 생성하고 Room 목록에 등록하는 함수
        std::shared_ptr<Room> CreateRoom();

        // 특정 ID의 Room을 조회하는 함수
        std::shared_ptr<Room> FindRoom(cna::RoomId roomId) const;

        // 새로운 플레이어가 입장할 수 있는 Room을 조회하는 함수
        std::shared_ptr<Room> FindAvailableRoom() const;

        // Room의 플레이어 수에 따라 대기열 상태를 갱신하는 함수
        void UpdateWaitingRoom(cna::RoomId roomId);

        // 특정 세션이 소속된 Room을 조회하는 함수
        std::shared_ptr<Room> FindRoomBySession(SessionId sessionId) const;

        // 세션과 소속 Room 간의 매핑을 등록하는 함수
        bool RegisterSessionRoom(SessionId sessionId, cna::RoomId roomId);

        // 특정 세션의 Room 소속 정보를 제거하는 함수
        void UnregisterSessionRoom(SessionId sessionId);

        // 특정 Room을 목록에서 제거하는 함수
        void RemoveRoom(cna::RoomId roomId);

        // 현재 관리 중인 모든 Room의 ID를 수집하는 함수
        void CollectRoomIds(std::vector<cna::RoomId>& ids) const;

        // 현재 관리 중인 Room 개수를 반환하는 함수
        std::size_t Count() const noexcept;

    private:
        // 새 Room에 부여할 고유 ID를 생성하는 함수
        cna::RoomId GenerateRoomId() noexcept;

        // 특정 Room을 입장 대기열에서 제거하는 함수
        void RemoveWaitingRoom(cna::RoomId roomId);

        // 다음에 생성할 Room에 부여할 ID
        cna::RoomId nextRoomId_ = 1;

        // 현재 서버에서 관리 중인 Room 목록
        std::unordered_map<cna::RoomId, std::shared_ptr<Room>> rooms_;

        // 각 세션이 소속된 Room의 ID를 관리하는 컨테이너
        std::unordered_map<SessionId, cna::RoomId> sessionRoomMap_;

        // 입장 대기 상태인 Room의 ID를 FIFO 순서로 관리하는 컨테이너
        std::deque<cna::RoomId> waitingRoomIds_;
    };
}