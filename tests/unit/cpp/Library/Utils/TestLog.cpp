#include "Utils/Log.hpp"

#include <gtest/gtest.h>
#include <regex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

TEST(
    LogTest, SendsMessagesToTheHandlerUntilItIsCleared
)
{
    std::vector<std::pair<LogLevel, std::string>> messages;
    setLogHandler([&messages](LogLevel level, std::string_view message) -> void {
        messages.emplace_back(level, message);
    });

    logMessage(LogLevel::Warning, "first");
    setLogHandler(nullptr);
    logMessage(LogLevel::Error, "second");

    ASSERT_EQ(messages.size(), 1U);
    EXPECT_EQ(messages.at(0).first, LogLevel::Warning);
    EXPECT_EQ(messages.at(0).second, "first");
}

TEST(
    LogTest, SurvivesAThrowingHandler
)
{
    setLogHandler([](LogLevel, std::string_view) -> void { throw std::runtime_error("failure"); });

    EXPECT_NO_THROW(logMessage(LogLevel::Info, "message"));

    setLogHandler(nullptr);
}

TEST(
    LogTest, WritesTheUtcTimeAndTheLevelToStderrByDefault
)
{
    testing::internal::CaptureStderr();
    logMessage(LogLevel::Warning, "Camera lost");
    const std::string output = testing::internal::GetCapturedStderr();

    const std::regex line(
        R"(\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}\.\d{3}Z \[UFeel\] warning: Camera lost\r?\n)"
    );
    EXPECT_TRUE(std::regex_match(output, line)) << output;
}
