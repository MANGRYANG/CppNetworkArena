#include "room_manager.h"

#include "room.h"

#include <algorithm>
#include <iostream>
#include <memory>

namespace cna::server
{
    std::shared_ptr<Room> RoomManager::CreateRoom()
    {
        // 새 Room에 부여할 고유 ID 생성
        const cna::RoomId roomId = GenerateRoomId();

        // Room 객체 생성
        std::shared_ptr<Room> room = std::make_shared<Room>(roomId);

        // 생성된 Room을 활성 Room 목록에 등록
        rooms_.emplace(roomId, room);

        // Room 생성 메시지 출력
        std::cout
            << "[RoomManager] Room created: roomId=" << roomId
            << ", activeRooms=" << Count() << '\n';

        return room;
    }

    std::shared_ptr<Room> RoomManager::FindRoom(const cna::RoomId roomId) const
    {
        // 요청한 ID에 해당하는 Room 검색
        const auto roomIterator = rooms_.find(roomId);

        // 해당 Room이 없는 경우 빈 shared_ptr 반환
        if (roomIterator == rooms_.end())
        {
            return nullptr;
        }

        // 요청한 ID에 해당하는 Room의 shared_ptr 반환
        return roomIterator->second;
    }

    std::shared_ptr<Room> RoomManager::FindAvailableRoom() const
    {
        // 대기열이 비어 있는 경우
        if (waitingRoomIds_.empty())
        {
            return nullptr;
        }

        // 대기열의 첫 번째 ID에 해당하는 Room 반환
        return FindRoom(waitingRoomIds_.front());
    }

    void RoomManager::UpdateWaitingRoom(const cna::RoomId roomId)
    {
        // 요청한 ID에 해당하는 Room 조회
        const auto room = FindRoom(roomId);

        // 상대 플레이어를 기다리는 Room이 아닌 경우 대기열에서 제거
        if (!room || room->GetPlayerCount() != 1 || !room->HasCapacity())
        {
            RemoveWaitingRoom(roomId);
            return;
        }

        // 해당 Room이 이미 대기열에 등록되어 있는지 확인
        const auto waitingIterator = std::find(waitingRoomIds_.begin(), waitingRoomIds_.end(), roomId);

        // 대기열에 등록되지 않은 경우 등록
        if (waitingIterator == waitingRoomIds_.end())
        {
            waitingRoomIds_.push_back(roomId);
        }
    }

    std::shared_ptr<Room> RoomManager::FindRoomBySession(const SessionId sessionId) const
    {
        // 세션에 해당하는 Room 소속 정보 검색
        const auto sessionIterator = sessionRoomMap_.find(sessionId);

        // 해당 세션의 소속 정보가 없는 경우
        if (sessionIterator == sessionRoomMap_.end())
        {
            return nullptr;
        }

        // 세션이 소속된 Room 조회
        return FindRoom(sessionIterator->second);
    }

    bool RoomManager::RegisterSessionRoom(const SessionId sessionId, const cna::RoomId roomId)
    {
        // 유효하지 않은 ID인 경우
        if (sessionId == 0 || roomId == 0)
        {
            return false;
        }

        // 등록되지 않은 Room인 경우
        if (!FindRoom(roomId))
        {
            return false;
        }

        // 세션과 Room 간의 매핑 등록
        return sessionRoomMap_.emplace(sessionId, roomId).second;
    }

    void RoomManager::UnregisterSessionRoom(const SessionId sessionId)
    {
        // 해당 세션의 Room 소속 정보 제거
        sessionRoomMap_.erase(sessionId);
    }

    void RoomManager::RemoveRoom(const cna::RoomId roomId)
    {
        // Room 목록에서 요청한 ID의 Room 제거
        const std::size_t removedCount = rooms_.erase(roomId);

        // 제거할 Room이 목록에 없는 경우
        if (removedCount == 0)
        {
            return;
        }

        // 제거된 Room에 대한 세션 소속 정보 정리
        std::erase_if
        (
            sessionRoomMap_,
            [roomId](const auto& entry)
            {
                return entry.second == roomId;
            }
        );

        // 제거된 Room을 입장 대기열에서 제거
        RemoveWaitingRoom(roomId);

        // Room 제거 메시지 출력
        std::cout
            << "[RoomManager] Room removed: roomId=" << roomId
            << ", activeRooms=" << Count() << '\n';
    }

    void RoomManager::CollectRoomIds(std::vector<cna::RoomId>& ids) const
    {
        // 이전에 수집한 Room ID 목록 초기화
        ids.clear();

        // 현재 Room 개수에 필요한 저장 공간 확보
        ids.reserve(rooms_.size());

        // 현재 관리 중인 모든 Room의 ID 수집
        for (const auto& entry : rooms_)
        {
            ids.push_back(entry.first);
        }
    }

    std::size_t RoomManager::Count() const noexcept
    {
        return rooms_.size();
    }

    cna::RoomId RoomManager::GenerateRoomId() noexcept
    {
        return nextRoomId_++;
    }

    void RoomManager::RemoveWaitingRoom(const cna::RoomId roomId)
    {
        // 해당 Room ID를 입장 대기열에서 제거
        std::erase(waitingRoomIds_, roomId);
    }
}