#include "Utils/CameraList.hpp"
#include "Utils/CameraReader.hpp"
#include "opencv2/core/hal/interface.h"
#include "opencv2/core/mat.hpp"
#include "opencv2/core/types.hpp"
#include "opencv2/videoio.hpp"

#include <chrono>
#include <cstdint>
#include <gtest/gtest.h>
#include <map>
#include <memory>
#include <string>
#include <utility>

namespace
{

struct CameraState
{
    bool canOpen = true;
    bool delivers = true;
    bool decodes = true;
    int opens = 0;
    int releases = 0;
    CameraSettings opened;
};

class FakeCamera final : public CameraDevice
{
public:

    explicit FakeCamera(
        CameraState& state
    )
        : state_(&state)
    {
    }

    auto open(
        const CameraSettings& settings
    ) -> bool override
    {
        ++state_->opens;
        state_->opened = settings;
        return state_->canOpen;
    }

    auto grab() -> bool override
    {
        return state_->delivers;
    }

    auto retrieve(
        cv::Mat& frame
    ) -> bool override
    {
        if (!state_->decodes)
        {
            return false;
        }
        frame = cv::Mat(2, 2, CV_8UC3, cv::Scalar::all(1));
        return true;
    }

    void release() override
    {
        ++state_->releases;
    }

private:

    CameraState* state_;
};

auto makeReader(
    CameraState& state, CameraReader::Clock::duration retryInterval = std::chrono::seconds(0)
) -> std::unique_ptr<CameraReader>
{
    return std::make_unique<CameraReader>(
        CameraSettings{}, std::make_unique<FakeCamera>(state), retryInterval
    );
}

struct CaptureState
{
    bool canOpen = true;
    bool delivers = true;
    std::string source;
    std::map<int, double> settings;
    int frame = 1;
    bool decoded = false;
    bool released = false;
};

class FakeCapture final : public cv::VideoCapture
{
public:

    explicit FakeCapture(
        CaptureState& state
    )
        : state_(&state)
    {
    }

    using cv::VideoCapture::open;

    auto open(
        const std::string& filename, int /*apiPreference*/
    ) -> bool override
    {
        state_->source = filename;
        return state_->canOpen;
    }

    auto open(
        int index, int /*apiPreference*/
    ) -> bool override
    {
        state_->source = std::to_string(index);
        return state_->canOpen;
    }

    void release() override
    {
        state_->released = true;
    }

    auto grab() -> bool override
    {
        if (state_->delivers && state_->decoded)
        {
            ++state_->frame;
        }
        return state_->delivers;
    }

    auto retrieve(
        cv::OutputArray image, int /*flag*/
    ) -> bool override
    {
        state_->decoded = true;
        cv::Mat(2, 2, CV_8UC1, cv::Scalar::all(state_->frame)).copyTo(image);
        return true;
    }

    auto set(
        int property, double value
    ) -> bool override
    {
        state_->settings[property] = value;
        return true;
    }

private:

    CaptureState* state_;
};

auto openCamera(
    CaptureState& state, CameraSettings settings = {}
) -> std::unique_ptr<CameraReader>
{
    return std::make_unique<CameraReader>(
        std::move(settings), makeOpenCvCamera(std::make_unique<FakeCapture>(state))
    );
}

} // namespace

TEST(
    CameraReaderTest, ReadsFramesFromTheOpenedCamera
)
{
    CameraState state;
    auto reader = makeReader(state);
    cv::Mat frame;

    EXPECT_EQ(reader->grab(), FrameRead::Frame);
    EXPECT_TRUE(reader->retrieve(frame));
    EXPECT_FALSE(frame.empty());
    EXPECT_EQ(state.opens, 1);
}

TEST(
    CameraReaderTest, ReportsACameraThatCannotBeOpenedAndRetriesAfterTheInterval
)
{
    CameraState state{.canOpen = false};
    auto reader = makeReader(state, std::chrono::hours(1));

    EXPECT_EQ(reader->grab(), FrameRead::CameraUnavailable);
    EXPECT_EQ(state.opens, 1);

    auto retrying = makeReader(state);
    state.canOpen = true;
    EXPECT_EQ(retrying->grab(), FrameRead::Frame);
}

TEST(
    CameraReaderTest, ReopensACameraThatStoppedSendingFrames
)
{
    CameraState state;
    auto reader = makeReader(state);
    ASSERT_EQ(reader->grab(), FrameRead::Frame);

    state.delivers = false;
    for (int read = 1; read < CameraReader::kMaxFailedReads; ++read)
    {
        EXPECT_EQ(reader->grab(), FrameRead::NoFrame);
    }
    EXPECT_EQ(reader->grab(), FrameRead::CameraUnavailable);
    EXPECT_EQ(state.releases, 1);

    state.delivers = true;
    EXPECT_EQ(reader->grab(), FrameRead::Frame);
    EXPECT_EQ(state.opens, 2);
}

TEST(
    CameraReaderTest, SwitchesToTheSelectedCameraAtOnce
)
{
    CameraState state;
    auto reader = makeReader(state, std::chrono::hours(1));
    ASSERT_EQ(reader->grab(), FrameRead::Frame);

    reader->select(
        {.path = "/dev/video2", .width = 1280, .height = 720, .format = CameraFormat::Mjpg}
    );

    EXPECT_EQ(state.releases, 1);
    EXPECT_EQ(state.opens, 2);
    EXPECT_EQ(state.opened.path, "/dev/video2");
    EXPECT_EQ(state.opened.width, 1280);
    EXPECT_EQ(state.opened.format, CameraFormat::Mjpg);
    EXPECT_EQ(reader->grab(), FrameRead::Frame);
}

TEST(
    CameraReaderTest, ReopensACameraThatSendsUnreadableFrames
)
{
    CameraState state{.decodes = false};
    auto reader = makeReader(state);
    cv::Mat frame;
    for (int read = 1; read < CameraReader::kMaxFailedReads; ++read)
    {
        ASSERT_EQ(reader->grab(), FrameRead::Frame);
        EXPECT_FALSE(reader->retrieve(frame));
    }
    EXPECT_EQ(state.releases, 0);
    EXPECT_FALSE(reader->retrieve(frame));
    EXPECT_EQ(state.releases, 1);

    state.decodes = true;
    EXPECT_EQ(reader->grab(), FrameRead::Frame);
    EXPECT_TRUE(reader->retrieve(frame));
    EXPECT_EQ(state.opens, 2);
}

TEST(
    OpenCvCameraTest, OpensTheCameraOfTheSettings
)
{
    CaptureState byIndex;
    const auto first = openCamera(byIndex, {.index = 3});
    EXPECT_EQ(byIndex.source, "3");
    EXPECT_TRUE(byIndex.settings.empty());

    CaptureState byPath;
    const auto second = openCamera(byPath, {.index = 3, .path = "1"});
    EXPECT_EQ(byPath.source, "1");
}

TEST(
    OpenCvCameraTest, AsksForTheSizeAndFormat
)
{
    CaptureState mjpg;
    const auto first =
        openCamera(mjpg, {.width = 1280, .height = 720, .format = CameraFormat::Mjpg});
    EXPECT_EQ(mjpg.settings.at(cv::CAP_PROP_FRAME_WIDTH), 1280);
    EXPECT_EQ(mjpg.settings.at(cv::CAP_PROP_FRAME_HEIGHT), 720);
    EXPECT_EQ(mjpg.settings.at(cv::CAP_PROP_FOURCC), cv::VideoWriter::fourcc('M', 'J', 'P', 'G'));

    CaptureState yuyv;
    const auto second = openCamera(yuyv, {.width = 1280, .format = CameraFormat::Yuyv});
    EXPECT_EQ(yuyv.settings.at(cv::CAP_PROP_FOURCC), cv::VideoWriter::fourcc('Y', 'U', 'Y', 'V'));
    EXPECT_FALSE(yuyv.settings.contains(cv::CAP_PROP_FRAME_WIDTH));
}

TEST(
    OpenCvCameraTest, ReportsACameraThatCannotBeOpened
)
{
    CaptureState state{.canOpen = false};
    const auto reader = openCamera(state, {.width = 640, .height = 480});

    EXPECT_EQ(reader->grab(), FrameRead::CameraUnavailable);
    EXPECT_TRUE(state.settings.empty());
}

TEST(
    OpenCvCameraTest, ReturnsTheLastGrabbedFrame
)
{
    CaptureState state;
    auto reader = openCamera(state);
    cv::Mat frame;

    ASSERT_EQ(reader->grab(), FrameRead::Frame);
    ASSERT_TRUE(reader->retrieve(frame));
    EXPECT_EQ(frame.at<std::uint8_t>(0, 0), 1);

    ASSERT_EQ(reader->grab(), FrameRead::Frame);
    ASSERT_EQ(reader->grab(), FrameRead::Frame);
    ASSERT_TRUE(reader->retrieve(frame));
    EXPECT_EQ(frame.at<std::uint8_t>(0, 0), 3);

    reader.reset();
    EXPECT_TRUE(state.released);
}

TEST(
    OpenCvCameraTest, MovesPastAFirstFrameThatIsNotRead
)
{
    CaptureState state;
    const auto reader = openCamera(state);
    cv::Mat frame;

    ASSERT_EQ(reader->grab(), FrameRead::Frame);
    ASSERT_EQ(reader->grab(), FrameRead::Frame);
    ASSERT_TRUE(reader->retrieve(frame));
    EXPECT_EQ(frame.at<std::uint8_t>(0, 0), 2);
}

TEST(
    OpenCvCameraTest, WaitsForACameraThatSendsNothingYet
)
{
    CaptureState state{.delivers = false};
    const auto reader = openCamera(state);
    cv::Mat frame;

    EXPECT_EQ(reader->grab(), FrameRead::NoFrame);

    state.delivers = true;
    EXPECT_EQ(reader->grab(), FrameRead::Frame);
    EXPECT_TRUE(reader->retrieve(frame));
}
