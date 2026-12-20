#ifdef NDEBUG
#include "platform/client_error_log.h"
#endif

#include "application/client_application.h"

#include <Windows.h>
#include <objbase.h>

#include <exception>
#include <iostream>

namespace
{
    using cna::client::ClientExitCode;

#ifdef NDEBUG
    // 클라이언트 종료 코드에 대응하는 사용자 안내 메시지를 반환하는 함수
    const wchar_t* GetErrorMessage(const ClientExitCode exitCode) noexcept
    {
        switch (exitCode)
        {
        case ClientExitCode::InitializationFailed:
            return L"게임 클라이언트 초기화에 실패했습니다.";

        case ClientExitCode::WindowCreationFailed:
            return L"게임 창을 생성할 수 없습니다.";

        case ClientExitCode::GraphicsInitializationFailed:
            return L"그래픽 초기화에 실패했습니다.\n" L"DirectX 11 지원 여부와 셰이더 파일을 확인해 주세요.";

        case ClientExitCode::UiInitializationFailed:
            return L"게임 UI 초기화에 실패했습니다.";

        case ClientExitCode::ResourceLoadingFailed:
            return L"게임 리소스를 불러올 수 없습니다.\n" L"게임 파일이 정상적으로 설치되어 있는지 확인해 주세요.";

        case ClientExitCode::ConnectionFailed:
            return L"게임 서버에 연결할 수 없습니다.\n" L"GameServer.exe의 실행 여부를 확인해 주세요.";

        case ClientExitCode::ConnectionLost:
            return L"게임 서버와의 연결이 끊어졌습니다.\n" L"서버 상태를 확인한 후 다시 실행해 주세요.";

        case ClientExitCode::RenderingFailed:
            return L"게임 화면을 렌더링하는 도중 오류가 발생했습니다.";

        case ClientExitCode::UnexpectedError:
        default:
            return L"예기치 않은 오류가 발생했습니다.";
        }
    }
#endif

    ClientExitCode RunClientApplication()
    {
        try
        {
            // 현재 GameClient 실행 모듈의 Win32 인스턴스 핸들 가져오기
            const HINSTANCE instanceHandle = GetModuleHandleW(nullptr);

            // 인스턴스 핸들을 가져오지 못한 경우
            if (!instanceHandle)
            {
                std::cerr
                    << "[GameClient] Failed to get module instance handle"
                    << '\n';

                return ClientExitCode::InitializationFailed;
            }

            // Win32 창과 네트워크 생명 주기를 공유하는 애플리케이션 객체 생성
            cna::client::ClientApplication application(instanceHandle);

            return application.Run();
        }

        // 예외 처리
        catch (const std::exception& exception)
        {
            std::cerr << "Client fatal error: " << exception.what() << '\n';

            return ClientExitCode::UnexpectedError;
        }
    }
}

// COM 초기화, 게임 실행 및 오류 처리를 수행하는 공통 함수
static int RunClientProcess()
{
#ifdef NDEBUG
    // 클라이언트 오류 로그 수집 시작
    cna::client::ClientErrorLog errorLog;
#endif

    // 클라이언트 종료 코드 초기화
    ClientExitCode exitCode = ClientExitCode::InitializationFailed;

    // WIC를 포함한 COM 기반 Windows 기능을 현재 스레드에서 사용할 수 있도록 초기화
    const HRESULT initializeComResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    if (FAILED(initializeComResult))
    {
        std::cerr
            << "[GameClient] Failed to initialize COM"
            << '\n';
    }

    else
    {
        // 클라이언트 실행 및 종료 코드 저장
        exitCode = RunClientApplication();
    }

#ifdef NDEBUG
    // 비정상 종료 시 사용자에게 오류 메시지 출력
    if (exitCode != ClientExitCode::Success)
    {
        // 오류 로그 파일 저장
        errorLog.Save();

        // 사용자에게 오류 원인 안내
        MessageBoxW
        (
            nullptr,
            GetErrorMessage(exitCode),
            L"CppNetworkArena",
            MB_OK | MB_ICONERROR
        );
    }
#endif

    // 현재 스레드에서 초기화한 COM 사용 종료
    if (SUCCEEDED(initializeComResult))
    {
        CoUninitialize();
    }

    // 운영체제에 프로세스 종료 코드 반환
    return (exitCode == ClientExitCode::Success) ? 0 : 1;
}

// 콘솔 서브시스템 진입점
int main(void)
{
    return RunClientProcess();
}

// Windows GUI 서브시스템 진입점
int WINAPI WinMain(_In_ HINSTANCE hInstance, _In_opt_ HINSTANCE hPrevInstance, _In_ LPSTR lpCmdLine, _In_ int nShowCmd)
{
    return RunClientProcess();
}