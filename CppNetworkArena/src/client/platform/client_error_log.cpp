#include "client_error_log.h"

#include <Windows.h>
#include <shlobj.h>

#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <memory>

namespace cna::client
{
    ClientErrorLog::ClientErrorLog()
    {
        // 출력 버퍼의 시작 위치와 끝 위치 설정
        setp(buffer_.data(), buffer_.data() + buffer_.size());

        // std::cerr의 출력 대상을 현재 버퍼로 변경
        previous_ = std::cerr.rdbuf(this);
    }

    ClientErrorLog::~ClientErrorLog()
    {
        // 기존 std::cerr 출력 버퍼 복원
        std::cerr.rdbuf(previous_);
    }

    ClientErrorLog::int_type ClientErrorLog::overflow(const int_type character)
    {
        // 기록할 문자가 없는 경우
        if (traits_type::eq_int_type(character, traits_type::eof()))
        {
            return traits_type::not_eof(character);
        }

        // 버퍼의 시작 위치부터 덮어쓰기 시작
        wrapped_ = true;

        // 출력 버퍼의 기록 위치 초기화
        setp(buffer_.data(), buffer_.data() + buffer_.size());

        // 현재 문자 기록
        return sputc(traits_type::to_char_type(character));
    }

    void ClientErrorLog::Save() const noexcept
    {
        // 기록된 오류 로그가 없는 경우
        if (!wrapped_ && pptr() == pbase())
        {
            return;
        }

        try
        {
            // 현재 사용자의 LocalAppData 경로 저장
            PWSTR rawPath = nullptr;

            const HRESULT result = SHGetKnownFolderPath
            (
                FOLDERID_LocalAppData,
                0,
                nullptr,
                &rawPath
            );

            // Windows API가 할당한 경로 문자열의 수명 관리
            const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> localAppData(rawPath, CoTaskMemFree);

            // LocalAppData 경로 조회에 실패한 경우
            if (FAILED(result) || !localAppData)
            {
                return;
            }

            // 오류 로그 저장 디렉터리 경로 구성
            const auto directory =
                std::filesystem::path(localAppData.get())
                / L"CppNetworkArena"
                / L"Logs";

            // 오류 로그 저장 디렉터리 생성
            std::filesystem::create_directories(directory);

            // 현재 시스템의 지역 시각 조회
            SYSTEMTIME time{};
            GetLocalTime(&time);

            // 현재 시각과 프로세스 ID를 이용하여 파일 이름 생성
            const auto fileName = std::format(
                L"GameClient-{:04}{:02}{:02}-{:02}{:02}{:02}-{:03}-{}.log",
                time.wYear,
                time.wMonth,
                time.wDay,
                time.wHour,
                time.wMinute,
                time.wSecond,
                time.wMilliseconds,
                GetCurrentProcessId()
            );

            // 오류 로그 파일 스트림 생성
            std::ofstream file;

            // 파일 열기 및 쓰기 실패 시 예외 발생 설정
            file.exceptions(std::ios::failbit | std::ios::badbit);

            // 오류 로그 파일 열기
            file.open(directory / fileName, std::ios::binary);

            // 버퍼의 시작 위치부터 덮어쓰기가 발생한 경우
            if (wrapped_)
            {
                // 현재 기록 위치부터 버퍼 끝까지 저장
                file.write(pptr(), epptr() - pptr());
            }

            // 버퍼 시작 위치부터 현재 기록 위치까지 저장
            file.write(pbase(), pptr() - pbase());

            // 오류 로그 파일 닫기
            file.close();
        }
        catch (const std::exception&)
        {
            // 로그 저장 실패가 기존 오류 처리에 영향을 주지 않도록 처리
            OutputDebugStringW(L"[GameClient] Failed to save the error log.\n");
        }
    }
}