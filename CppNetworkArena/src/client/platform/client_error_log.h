#pragma once

#include <array>
#include <cstddef>
#include <streambuf>

namespace cna::client
{
    // 클라이언트의 최근 오류 출력을 보관하는 클래스
    class ClientErrorLog final : private std::streambuf
    {
    public:
        ClientErrorLog();
        ~ClientErrorLog() override;

        // 복사 생성자 및 복사 대입 연산자 삭제
        ClientErrorLog(const ClientErrorLog&) = delete;
        ClientErrorLog& operator=(const ClientErrorLog&) = delete;

        // 이동 생성자 및 이동 대입 연산자 삭제
        ClientErrorLog(ClientErrorLog&&) = delete;
        ClientErrorLog& operator=(ClientErrorLog&&) = delete;

        // 버퍼에 저장된 오류 로그를 파일로 저장하는 함수
        void Save() const noexcept;

    private:
        // 출력 버퍼의 용량을 초과한 경우 호출되는 함수
        int_type overflow(int_type character) override;

        // 오류 로그 버퍼의 최대 용량
        static constexpr std::size_t BufferCapacity = 8192;

        // 오류 로그를 보관하는 고정 크기 버퍼
        std::array<char, BufferCapacity> buffer_;

        // 기존 std::cerr 출력 버퍼
        std::streambuf* previous_ = nullptr;

        // 버퍼의 시작 위치부터 덮어쓰기가 발생했는지 여부
        bool wrapped_ = false;
    };
}