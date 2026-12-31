#include "HeartRate/SensorHeartRateSource.hpp"
#include "HeartRate/UFeelHeartRateStatus.hpp"
#include "Library/HeartRate/TestSupport/HeartRateTestHelpers.hpp"
#include "Library/HeartRate/TestSupport/LocalHttpServer.hpp"
#include "Library/HeartRate/TestSupport/TestSocket.hpp"
#include "Utils/Log.hpp"
#ifndef _WIN32
#include "Library/TestSupport/EnvironmentVariable.hpp"
#endif

#include <cstdint>
#include <gtest/gtest.h>
#include <string>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <mutex>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#else
#include <arpa/inet.h>
#include <asm-generic/socket.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#endif

namespace
{

struct LogEntry
{
    LogLevel level;
    std::string message;
};

class LogRecorder
{
public:

    LogRecorder()
    {
        setLogHandler([this](LogLevel level, std::string_view message) -> void {
            const std::scoped_lock lock(mutex_);
            entries_.push_back({.level = level, .message = std::string(message)});
        });
    }

    LogRecorder(const LogRecorder&) = delete;
    LogRecorder(LogRecorder&&) = delete;
    auto operator=(const LogRecorder&) -> LogRecorder& = delete;
    auto operator=(LogRecorder&&) -> LogRecorder& = delete;

    ~LogRecorder()
    {
        setLogHandler({});
    }

    [[nodiscard]] auto count() const -> std::size_t
    {
        const std::scoped_lock lock(mutex_);
        return entries_.size();
    }

    [[nodiscard]] auto count(
        LogLevel level, std::string_view text = {}
    ) const -> int
    {
        const std::scoped_lock lock(mutex_);
        int found = 0;
        for (const auto& entry : entries_)
        {
            if (entry.level == level && (text.empty() || entry.message.contains(text)))
            {
                ++found;
            }
        }
        return found;
    }

    [[nodiscard]] auto waitFor(
        LogLevel level, std::string_view text, int occurrences = 1
    ) const -> bool
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (std::chrono::steady_clock::now() < deadline)
        {
            if (count(level, text) >= occurrences)
            {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return count(level, text) >= occurrences;
    }

private:

    mutable std::mutex mutex_;
    std::vector<LogEntry> entries_;
};


} // namespace

TEST(
    SensorHeartRateSourceTest, ReadsBpmFromSuccessfulJsonResponse
)
{
    const LocalHttpServer server(200, R"({"bpm": 72})");
    ASSERT_TRUE(server.isReady());
    const SensorHeartRateSource source(server.url());

    const auto result = waitForHeartRate(source, HeartRateStatus::Valid, 72);

    EXPECT_EQ(result.bpm, 72U);
    EXPECT_EQ(result.status, HeartRateStatus::Valid);
}

TEST(
    SensorHeartRateSourceTest, ReturnsRequestFailedForHttpError
)
{
    const LocalHttpServer server(503, R"({"error": "unavailable"})");
    ASSERT_TRUE(server.isReady());
    const SensorHeartRateSource source(server.url());

    const auto result = waitForHeartRate(source, HeartRateStatus::RequestFailed);

    EXPECT_EQ(result.bpm, 0U);
    EXPECT_EQ(result.status, HeartRateStatus::RequestFailed);
}

TEST(
    SensorHeartRateSourceTest, ReturnsRequestFailedWhenServerCannotBeReached
)
{
    const SensorHeartRateSource source("http://127.0.0.1:1");

    const auto result = waitForHeartRate(source, HeartRateStatus::RequestFailed);

    EXPECT_EQ(result.bpm, 0U);
    EXPECT_EQ(result.status, HeartRateStatus::RequestFailed);
}

TEST(
    SensorHeartRateSourceTest, ReturnsJsonParseErrorForMalformedJson
)
{
    const LocalHttpServer server(200, R"({"bpm": )");
    ASSERT_TRUE(server.isReady());
    const SensorHeartRateSource source(server.url());

    const auto result = waitForHeartRate(source, HeartRateStatus::JsonParseError);

    EXPECT_EQ(result.bpm, 0U);
    EXPECT_EQ(result.status, HeartRateStatus::JsonParseError);
}

TEST(
    SensorHeartRateSourceTest, ReturnsJsonParseOutOfRangeWhenBpmIsMissing
)
{
    const LocalHttpServer server(200, R"({"heart_rate": 72})");
    ASSERT_TRUE(server.isReady());
    const SensorHeartRateSource source(server.url());

    const auto result = waitForHeartRate(source, HeartRateStatus::JsonParseOutOfRange);

    EXPECT_EQ(result.bpm, 0U);
    EXPECT_EQ(result.status, HeartRateStatus::JsonParseOutOfRange);
}

TEST(
    SensorHeartRateSourceTest, RejectsABpmOutsideTheBounds
)
{
    for (const std::string bpm : {"900", "251", "19", "5", "0", "-5", "4294967368"})
    {
        const LocalHttpServer server(200, R"({"bpm": )" + bpm + "}");
        ASSERT_TRUE(server.isReady());
        const SensorHeartRateSource source(server.url());

        const auto result = waitForHeartRate(source, HeartRateStatus::JsonParseOutOfRange);

        EXPECT_EQ(result.bpm, 0U) << bpm;
        EXPECT_EQ(result.status, HeartRateStatus::JsonParseOutOfRange) << bpm;
    }
}

TEST(
    SensorHeartRateSourceTest, AcceptsTheBounds
)
{
    for (const std::uint32_t bpm : {20U, 250U})
    {
        const LocalHttpServer server(200, R"({"bpm": )" + std::to_string(bpm) + "}");
        ASSERT_TRUE(server.isReady());
        const SensorHeartRateSource source(server.url());

        EXPECT_EQ(waitForHeartRate(source, HeartRateStatus::Valid, bpm).bpm, bpm);
    }
}

TEST(
    SensorHeartRateSourceTest, ReturnsJsonParseErrorWhenBpmHasWrongType
)
{
    const LocalHttpServer server(200, R"({"bpm": "72"})");
    ASSERT_TRUE(server.isReady());
    const SensorHeartRateSource source(server.url());

    const auto result = waitForHeartRate(source, HeartRateStatus::JsonParseError);

    EXPECT_EQ(result.bpm, 0U);
    EXPECT_EQ(result.status, HeartRateStatus::JsonParseError);
}

TEST(
    SensorHeartRateSourceTest, StaysOnTheSensorWhenItRedirects
)
{
    const LocalHttpServer elsewhere(200, R"({"bpm": 90})");
    ASSERT_TRUE(elsewhere.isReady());
    const LocalHttpServer server(302, "", "Location: " + elsewhere.url() + "\r\n");
    ASSERT_TRUE(server.isReady());
    const SensorHeartRateSource source(server.url());

    const auto result = waitForHeartRate(source, HeartRateStatus::RequestFailed);

    EXPECT_EQ(result.bpm, 0U);
    EXPECT_EQ(result.status, HeartRateStatus::RequestFailed);
}

TEST(
    SensorHeartRateSourceTest, StaysSilentWhenSensorNeverResponds
)
{
    const LogRecorder log;
    const LocalHttpServer server(503, R"({"error": "unavailable"})");
    ASSERT_TRUE(server.isReady());
    const SensorHeartRateSource source(server.url());

    const auto result = waitForHeartRate(source, HeartRateStatus::RequestFailed);
    ASSERT_EQ(result.status, HeartRateStatus::RequestFailed);
    std::this_thread::sleep_for(std::chrono::milliseconds(500));

    EXPECT_EQ(log.count(), 0U);
}

TEST(
    SensorHeartRateSourceTest, LogsWarningOnceForRepeatedFailuresAfterWorking
)
{
    const LogRecorder log;
    std::optional<LocalHttpServer> server;
    server.emplace(200, R"({"bpm": 72})");
    ASSERT_TRUE(server->isReady());
    const std::string url = server->url();
    const SensorHeartRateSource source(url);

    ASSERT_EQ(waitForHeartRate(source, HeartRateStatus::Valid, 72).status, HeartRateStatus::Valid);
    EXPECT_EQ(log.count(), 0U);

    server.reset();
    ASSERT_EQ(
        waitForHeartRate(source, HeartRateStatus::RequestFailed).status,
        HeartRateStatus::RequestFailed
    );
    ASSERT_TRUE(log.waitFor(LogLevel::Warning, "failed request"));
    std::this_thread::sleep_for(std::chrono::milliseconds(1500));

    EXPECT_EQ(log.count(LogLevel::Warning, "failed request"), 1);
    EXPECT_EQ(log.count(LogLevel::Warning, url), 1);
    EXPECT_EQ(log.count(LogLevel::Info), 0);
}

TEST(
    SensorHeartRateSourceTest, LogsInfoOnceWhenSensorRecovers
)
{
    const LogRecorder log;
    LocalHttpServer server;
    ASSERT_TRUE(server.isReady());
    server.setResponse(200, R"({"bpm": 72})");
    const SensorHeartRateSource source(server.url());

    ASSERT_EQ(waitForHeartRate(source, HeartRateStatus::Valid, 72).status, HeartRateStatus::Valid);
    EXPECT_EQ(log.count(), 0U);

    server.setResponse(503, R"({"error": "unavailable"})");
    ASSERT_EQ(
        waitForHeartRate(source, HeartRateStatus::RequestFailed).status,
        HeartRateStatus::RequestFailed
    );
    ASSERT_TRUE(log.waitFor(LogLevel::Warning, "failed request"));

    server.setResponse(200, R"({"bpm": 76})");
    ASSERT_EQ(waitForHeartRate(source, HeartRateStatus::Valid, 76).status, HeartRateStatus::Valid);
    ASSERT_TRUE(log.waitFor(LogLevel::Info, "recovered"));
    const int recoveredRequests = server.requests();
    ASSERT_TRUE(server.waitForRequests(recoveredRequests + 3));

    EXPECT_EQ(log.count(LogLevel::Warning, "failed request"), 1);
    EXPECT_EQ(log.count(LogLevel::Info, "recovered"), 1);
}

#ifndef _WIN32
TEST(
    SensorHeartRateSourceTest, IgnoresTheProxyOfTheComputer
)
{
    const LocalHttpServer proxy(200, R"({"bpm": 90})");
    const LocalHttpServer server(200, R"({"bpm": 72})");
    ASSERT_TRUE(proxy.isReady());
    ASSERT_TRUE(server.isReady());
    const EnvironmentVariable variable("http_proxy", proxy.url());
    const SensorHeartRateSource source(server.url());

    EXPECT_EQ(waitForHeartRate(source, HeartRateStatus::Valid, 72).bpm, 72U);
}
#endif
