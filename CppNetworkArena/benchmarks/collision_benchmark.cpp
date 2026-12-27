#include <benchmark/benchmark.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <optional>
#include <random>
#include <vector>

namespace
{
    // 플레이어가 최대 세기의 입력으로 이동할 때의 초당 이동 속도
    constexpr float PlayerMoveSpeed = 5.0f;

    // Dash 사용 중인 플레이어의 초당 이동 속도
    constexpr float PlayerDashSpeed = 15.0f;

    // 플레이어 간 충돌 판정에 사용할 원형 충돌 영역의 반지름
    constexpr float PlayerCollisionRadius = 0.15f;

    // 플레이어 상태 관리를 위한 구조체
    struct PlayerState
    {
        // 플레이어 X 좌표 위치
        float positionX = 0.0f;
        // 플레이어 Y 좌표 위치
        float positionY = 0.0f;

        // X축 플레이어 이동 방향
        float directionX = 0.0f;
        // Y축 플레이어 이동 방향
        float directionY = 0.0f;

        // 진행 중인 Dash의 X축 이동 방향
        float dashDirectionX = 0.0f;
        // 진행 중인 Dash의 Y축 이동 방향
        float dashDirectionY = 0.0f;

        // 현재 Dash가 끝날 때까지 남은 시간
        float dashRemainingSeconds = 0.0f;
    };

    // 등속 이동하는 플레이어의 초기 위치와 초당 속도를 저장할 구조체
    struct PlayerMovement
    {
        float startX = 0.0f;
        float startY = 0.0f;

        float velocityX = 0.0f;
        float velocityY = 0.0f;
    };

    // 한 Tick 내 이동 구간의 경계 시점
    struct MovementBoundaries
    {
        std::array<float, 4> times{};
        std::size_t count = 0;
    };

    // 한 Tick의 충돌 검사에 필요한 입력 데이터
    struct CollisionTestCase
    {
        PlayerState firstPlayer;
        PlayerState secondPlayer;
        float deltaSeconds = 0.016f;
    };

    // 시나리오별 테스트 케이스 개수
    constexpr std::size_t TestCaseCount = 100'000;

    // 각 테스트 시나리오를 측정하기 위한 열거형
    enum class CollisionScenario
    {
        FarApproaching,     // 원거리 접근 시나리오
        FarSeparating,      // 원거리 이탈 시나리오
        NearApproaching,    // 근거리 접근 시나리오
        NearSeparating,     // 근거리 이탈 시나리오
        HeadOnCollision,    // 정면 충돌 시나리오 (조기 반환 조건이 성립하지 않을 때 발생하는 추가 연산 비용 측정)
        Mixed               // 각 시나리오를 20% 확률로 선택
    };

    // 한 Tick 내에서 두 플레이어의 Dash 경계를 수집하는 함수
    MovementBoundaries CollectPlayerMovementBoundaries(const PlayerState& firstPlayerState, const PlayerState& secondPlayerState, const float deltaSeconds)
    {
        MovementBoundaries boundaries{};

        // Tick 시작 시점
        boundaries.times[boundaries.count++] = 0.0f;

        // 첫 번째 플레이어의 Dash가 현재 Tick 내부에서 종료되는 경우
        if (firstPlayerState.dashRemainingSeconds > 0.0f && firstPlayerState.dashRemainingSeconds < deltaSeconds)
        {
            boundaries.times[boundaries.count++] = firstPlayerState.dashRemainingSeconds;
        }

        // 두 번째 플레이어의 Dash가 현재 Tick 내부에서 종료되는 경우
        if (secondPlayerState.dashRemainingSeconds > 0.0f && secondPlayerState.dashRemainingSeconds < deltaSeconds)
        {
            // 두 플레이어의 Dash 종료 시점이 일치하지 않는 경우에만 추가
            if (firstPlayerState.dashRemainingSeconds != secondPlayerState.dashRemainingSeconds)
            {
                boundaries.times[boundaries.count++] = secondPlayerState.dashRemainingSeconds;
            }
        }

        // Tick 종료 시점
        boundaries.times[boundaries.count++] = deltaSeconds;

        // 시간 순서대로 정렬
        std::sort(boundaries.times.begin(), boundaries.times.begin() + boundaries.count);

        return boundaries;
    }

    // 특정 시간 동안 두 플레이어가 충돌하는 가장 빠른 시각을 계산하는 함수
    template<bool UseDirectionCheck>
    std::optional<float> FindPlayerCollisionTime(const PlayerMovement& firstPlayerMovement, const PlayerMovement& secondPlayerMovement, const float deltaSeconds) noexcept
    {
        // 시작 시점에서 첫 번째 플레이어에 대한 두 번째 플레이어의 상대 위치
        const float relativeStartX = secondPlayerMovement.startX - firstPlayerMovement.startX;
        const float relativeStartY = secondPlayerMovement.startY - firstPlayerMovement.startY;

        // 첫 번째 플레이어에 대한 두 번째 플레이어의 상대 속도
        const float relativeVelocityX = secondPlayerMovement.velocityX - firstPlayerMovement.velocityX;
        const float relativeVelocityY = secondPlayerMovement.velocityY - firstPlayerMovement.velocityY;

        // 두 플레이어 충돌 영역의 반지름 합
        const float collisionDistance = PlayerCollisionRadius * 2.0f;

        const float c = relativeStartX * relativeStartX + relativeStartY * relativeStartY - collisionDistance * collisionDistance;

        // 시작 시점부터 이미 충돌 상태인 경우
        if (c <= 0.0f)
        {
            return 0.0f;
        }

        const float a = relativeVelocityX * relativeVelocityX + relativeVelocityY * relativeVelocityY;

        // 상대 이동이 거의 없는 경우
        constexpr float kEpsilon = 1e-6f;
        if (a < kEpsilon)
        {
            return std::nullopt;
        }

        const float b = 2.0f * (relativeStartX * relativeVelocityX + relativeStartY * relativeVelocityY);

        // 현재 등속 구간에서 두 플레이어 사이의 거리가 줄어들지 않는 경우
        if constexpr (UseDirectionCheck)
        {
            if (b >= 0.0f)
            {
                return std::nullopt;
            }
        }

        // 상대 이동 선분과 충돌 원 사이의 교차 여부를 판단하기 위한 판별식
        const float discriminant = b * b - 4.0f * a * c;

        // 상대 이동 선분과 충돌 원이 교차하거나 접하지 않는 경우
        if (discriminant < 0.0f)
        {
            return std::nullopt;
        }

        // 현재 이동 유지 시 가장 먼저 충돌 영역에 진입하는 시간 계산
        const float collisionTime = (-b - std::sqrt(discriminant)) / (2.0f * a);

        // 충돌 시점이 현재 이동 구간 외부에 있는 경우
        if (collisionTime < 0.0f || collisionTime > deltaSeconds)
        {
            return std::nullopt;
        }

        // 시작 시점부터 실제 충돌까지 경과한 시간 반환
        return collisionTime;
    }

    template<bool UseDirectionCheck, bool UseDistanceCheck>
    std::optional<float> FindPlayerCollisionTimeDuringTick(const PlayerState& firstPlayerState, const PlayerState& secondPlayerState, const float deltaSeconds)
    {
        // Tick 시작 시점에서의 첫 번째 플레이어 위치
        float firstStartX = firstPlayerState.positionX;
        float firstStartY = firstPlayerState.positionY;

        // Tick 시작 시점에서의 두 번째 플레이어 위치
        float secondStartX = secondPlayerState.positionX;
        float secondStartY = secondPlayerState.positionY;

        if constexpr (UseDistanceCheck)
        {
            // Tick 시작 시점에서의 두 플레이어 상대 위치
            const float relativeStartX = secondStartX - firstStartX;
            const float relativeStartY = secondStartY - firstStartY;

            // Tick 시작 시점에서의 두 플레이어 거리 제곱
            const float distanceSquared = relativeStartX * relativeStartX + relativeStartY * relativeStartY;

            // 해당 Tick 내 충돌이 가능한 최대 거리
            const float maxCollisionDistance = (PlayerCollisionRadius + PlayerDashSpeed * deltaSeconds) * 2.0f;

            // 최대 속력으로 접근하더라도 충돌할 수 없는 경우
            if (distanceSquared > maxCollisionDistance * maxCollisionDistance)
            {
                return std::nullopt;
            }
        }

        // 한 Tick 내의 두 플레이어의 Dash 경계 수집
        const MovementBoundaries boundaries = CollectPlayerMovementBoundaries(firstPlayerState, secondPlayerState, deltaSeconds);

        // Dash 경계로 구분한 모든 구간 순회
        for (std::size_t i = 0; i + 1 < boundaries.count; ++i)
        {
            const float segmentStartTime = boundaries.times[i];
            const float segmentEndTime = boundaries.times[i + 1];

            const float segmentDeltaSeconds = segmentEndTime - segmentStartTime;

            // 현재 구간에서 각 플레이어가 Dash 상태인지 판단
            const bool firstPlayerDashing = firstPlayerState.dashRemainingSeconds > segmentStartTime;
            const bool secondPlayerDashing = secondPlayerState.dashRemainingSeconds > segmentStartTime;

            const float firstVelocityX = firstPlayerDashing
                ? firstPlayerState.dashDirectionX * PlayerDashSpeed
                : firstPlayerState.directionX * PlayerMoveSpeed;

            const float firstVelocityY = firstPlayerDashing
                ? firstPlayerState.dashDirectionY * PlayerDashSpeed
                : firstPlayerState.directionY * PlayerMoveSpeed;

            const float secondVelocityX = secondPlayerDashing
                ? secondPlayerState.dashDirectionX * PlayerDashSpeed
                : secondPlayerState.directionX * PlayerMoveSpeed;

            const float secondVelocityY = secondPlayerDashing
                ? secondPlayerState.dashDirectionY * PlayerDashSpeed
                : secondPlayerState.directionY * PlayerMoveSpeed;

            const PlayerMovement firstMovement{ firstStartX, firstStartY, firstVelocityX, firstVelocityY };
            const PlayerMovement secondMovement{ secondStartX, secondStartY, secondVelocityX, secondVelocityY };

            // 현재 구간에서의 플레이어 간 충돌 검사
            const std::optional<float> collisionTime = FindPlayerCollisionTime<UseDirectionCheck>(firstMovement, secondMovement, segmentDeltaSeconds);

            // 충돌이 감지된 경우 Tick 시작 시점에서 충돌까지 걸리는 시간 반환
            if (collisionTime)
            {
                return segmentStartTime + *collisionTime;
            }

            // 충돌하지 않은 경우 다음 구간에서의 플레이어 시작 위치 계산
            firstStartX += firstVelocityX * segmentDeltaSeconds;
            firstStartY += firstVelocityY * segmentDeltaSeconds;

            secondStartX += secondVelocityX * segmentDeltaSeconds;
            secondStartY += secondVelocityY * segmentDeltaSeconds;
        }

        return std::nullopt;
    }

    // 지정된 시나리오에 해당하는 충돌 검사 데이터 생성
    std::vector<CollisionTestCase> GenerateCollisionTestCases(const CollisionScenario scenario, const std::size_t count)
    {
        // 동일한 테스트 데이터 재현을 위한 고정 시드
        std::mt19937 randomEngine(20261227);

        // 테스트 시나리오별 플레이어 간 초기 거리의 난수 균등분포 정의
        std::uniform_real_distribution<float> farDistance(0.8f, 5.7f);
        std::uniform_real_distribution<float> nearDistance(0.301f, 0.77f);
        std::uniform_real_distribution<float> collisionDistance(0.301f, 0.44f);

        // 테스트 시나리오별 플레이어 이동 방향 각도의 난수 균등분포 정의
        std::uniform_real_distribution<float> angleDistribution(-1.4f, 1.4f);

        // 대쉬 상태 및 테스트 시나리오의 난수 균등분포 정의
        std::uniform_int_distribution<int> dashDistribution(0, 3);
        std::uniform_int_distribution<int> scenarioDistribution(0, 4);

        std::vector<CollisionTestCase> testCases;
        testCases.reserve(count);

        for (std::size_t i = 0; i < count; ++i)
        {
            CollisionTestCase testCase{};

            // 혼합 시나리오인 경우 무작위 시나리오 선택
            const CollisionScenario currentScenario = (scenario == CollisionScenario::Mixed)
                ? static_cast<CollisionScenario>(scenarioDistribution(randomEngine))
                : scenario;

            // 두 플레이어 사이의 초기 거리
            float distance = 0.0f;

            // 두 플레이어의 접근 및 이탈을 결정하는 X축 이동 방향 부호
            float directionSign = 1.0f;

            switch (currentScenario)
            {
            case CollisionScenario::FarApproaching:
                distance = farDistance(randomEngine);
                break;

            case CollisionScenario::FarSeparating:
                distance = farDistance(randomEngine);
                directionSign = -1.0f;
                break;

            case CollisionScenario::NearApproaching:
                distance = nearDistance(randomEngine);
                break;

            case CollisionScenario::NearSeparating:
                distance = nearDistance(randomEngine);
                directionSign = -1.0f;
                break;

            case CollisionScenario::HeadOnCollision:
                distance = collisionDistance(randomEngine);
                break;

            default:
                throw std::logic_error("Invalid collision scenario");
            }

            // 테스트 케이스의 플레이어 상태 참조
            PlayerState& first = testCase.firstPlayer;
            PlayerState& second = testCase.secondPlayer;

            // 두 플레이어의 초기 위치 설정
            first.positionX = -distance * 0.5f;
            first.positionY = 0.0f;

            second.positionX = distance * 0.5f;
            second.positionY = 0.0f;

            // 정면충돌인 경우 X축 방향으로만 이동
            const bool isHeadOn = (currentScenario == CollisionScenario::HeadOnCollision);
            const float firstAngle = isHeadOn ? 0.0f : angleDistribution(randomEngine);
            const float secondAngle = isHeadOn ? 0.0f : angleDistribution(randomEngine);

            // 일반 이동 방향 설정
            first.directionX = directionSign * std::cos(firstAngle);
            first.directionY = std::sin(firstAngle);

            second.directionX = -directionSign * std::cos(secondAngle);
            second.directionY = std::sin(secondAngle);

            // 대쉬 방향 설정
            first.dashDirectionX = first.directionX;
            first.dashDirectionY = first.directionY;

            second.dashDirectionX = second.directionX;
            second.dashDirectionY = second.directionY;

            // 대쉬 잔여 시간 설정
            switch (dashDistribution(randomEngine))
            {
            case 0:
                // 두 플레이어 모두 일반 이동
                break;

            case 1:
                // 두 플레이어 모두 대쉬 유지
                first.dashRemainingSeconds = 0.08f;
                second.dashRemainingSeconds = 0.08f;
                break;

            case 2:
                // 첫 번째 플레이어만 Tick 도중 대쉬 종료
                first.dashRemainingSeconds = 0.006f;
                break;

            case 3:
                // 두 플레이어가 서로 다른 시점에 대쉬 종료
                first.dashRemainingSeconds = 0.011f;
                second.dashRemainingSeconds = 0.004f;
                break;
            }

            testCases.push_back(testCase);
        }

        return testCases;
    }

    // 최적화 적용 여부에 따른 충돌 검사 성능 측정
    template<bool UseDirectionCheck, bool UseDistanceCheck>
    void BM_PlayerCollision(benchmark::State& state)
    {
        // 테스트 시나리오 결정
        const auto scenario = static_cast<CollisionScenario>(state.range(0));

        // 측정에 사용할 테스트 데이터 생성
        const auto testCases = GenerateCollisionTestCases(scenario, TestCaseCount);

        // 충돌 검사 실행 시간 측정
        while (state.KeepRunningBatch(TestCaseCount))
        {
            for (const CollisionTestCase& testCase : testCases)
            {
                auto collisionTime =
                    FindPlayerCollisionTimeDuringTick<UseDirectionCheck, UseDistanceCheck>
                    (
                        testCase.firstPlayer,
                        testCase.secondPlayer,
                        testCase.deltaSeconds
                    );

                benchmark::DoNotOptimize(collisionTime);
            }
        }
    }

    // 벤치마크 테스트 시나리오 및 측정 조건 설정
    void ConfigureCollisionBenchmark(benchmark::internal::Benchmark* benchmark)
    {
        benchmark
            // 테스트 시나리오별 실행 인자 등록
            ->Arg(static_cast<int>(CollisionScenario::FarApproaching))
            ->Arg(static_cast<int>(CollisionScenario::FarSeparating))
            ->Arg(static_cast<int>(CollisionScenario::NearApproaching))
            ->Arg(static_cast<int>(CollisionScenario::NearSeparating))
            ->Arg(static_cast<int>(CollisionScenario::HeadOnCollision))
            ->Arg(static_cast<int>(CollisionScenario::Mixed))

            // 시나리오별 10회 반복 측정
            ->Repetitions(10);
    }

    // 최적화 미적용 벤치마크 등록
    BENCHMARK_TEMPLATE(BM_PlayerCollision, false, false)
        ->Name("CCD/Baseline")
        ->Apply(ConfigureCollisionBenchmark);

    // 방향 기반 최적화 단독 적용 벤치마크 등록
    BENCHMARK_TEMPLATE(BM_PlayerCollision, true, false)
        ->Name("CCD/Direction")
        ->Apply(ConfigureCollisionBenchmark);

    // 거리 기반 최적화 단독 적용 벤치마크 등록
    BENCHMARK_TEMPLATE(BM_PlayerCollision, false, true)
        ->Name("CCD/Distance")
        ->Apply(ConfigureCollisionBenchmark);

    // 거리 및 방향 기반 최적화 동시 적용 벤치마크 등록
    BENCHMARK_TEMPLATE(BM_PlayerCollision, true, true)
        ->Name("CCD/Combined")
        ->Apply(ConfigureCollisionBenchmark);
}

BENCHMARK_MAIN();