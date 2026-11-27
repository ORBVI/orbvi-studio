#include "orbvi_studio/stream_demand.hpp"

#include <cstdlib>
#include <iostream>
#include <string>

namespace {

using orbvi_studio::StreamDemand;
using orbvi_studio::StreamDemandTracker;

void Expect(bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

void TestResolvedRawTopicsShareDemandWithoutGuessingIdentity() {
  StreamDemandTracker tracker;
  tracker.RegisterChannel(40, "/orbvi/raw/front/image/compressed");
  tracker.RegisterChannel(41, "/orbvi/raw/port_0/image/compressed");
  tracker.RegisterChannel(42, "/orbvi/raw/camera_0/image/compressed");
  for (const auto channel : {40, 41, 42}) tracker.Subscribe(channel, 100);
  Expect(tracker.SubscriberCount(StreamDemand::RawFisheye) == 3,
         "direction, connector and diagnostic topics must request the same SDK stream");
  Expect(tracker.IsTopicRequested("/orbvi/raw/front/image/compressed") &&
             !tracker.IsTopicRequested("/orbvi/raw/rear/image/compressed"),
         "raw crop demand must remain per topic");
  tracker.Unsubscribe(40, 100);
  Expect(!tracker.IsTopicRequested("/orbvi/raw/front/image/compressed") &&
             tracker.IsRequested(StreamDemand::RawFisheye),
         "closing directional panel must not stop diagnostic/connector subscribers");
  tracker.ClearSubscriptions();
  Expect(!tracker.IsRequested(StreamDemand::RawFisheye),
         "disconnect must release demand for every identity kind");
}

void TestControlTopicsDoNotRequestSdkStreams() {
  StreamDemandTracker tracker;
  tracker.RegisterChannel(1, "/orbvi/device/status");
  tracker.Subscribe(1, 100);

  Expect(
      !tracker.IsRequested(StreamDemand::RawFisheye),
      "status-only subscribers must not start raw image delivery");
  Expect(
      !tracker.IsRequested(StreamDemand::PanoDisplay),
      "status-only subscribers must not start panorama delivery");
}

void TestPoseStreamsHaveIndependentDemand() {
  StreamDemandTracker tracker;
  tracker.RegisterChannel(50, "/orbvi/vio/propagated/odometry");
  tracker.RegisterChannel(51, "/orbvi/vio/optimized/pose");
  tracker.Subscribe(50, 100);
  Expect(tracker.IsRequested(StreamDemand::PredictedPose) &&
             !tracker.IsRequested(StreamDemand::OptimizedPose),
         "predicted pose must not request optimized pose");
  tracker.Subscribe(51, 100);
  tracker.Unsubscribe(50, 100);
  Expect(!tracker.IsRequested(StreamDemand::PredictedPose) &&
             tracker.IsRequested(StreamDemand::OptimizedPose),
         "each pose subscription must stop independently");
}

void TestSdkStreamLivesUntilItsLastTopicSubscriberLeaves() {
  StreamDemandTracker tracker;
  tracker.RegisterChannel(10, "/orbvi/raw/camera_2/image/compressed");
  tracker.RegisterChannel(11, "/orbvi/raw/camera_3/image/compressed");

  tracker.Subscribe(10, 100);
  tracker.Subscribe(11, 100);
  Expect(
      tracker.SubscriberCount(StreamDemand::RawFisheye) == 2,
      "two raw image subscriptions should share one SDK stream demand");
  Expect(
      tracker.IsTopicRequested(
          "/orbvi/raw/camera_2/image/compressed"),
      "the subscribed raw camera topic should be requested");

  tracker.Unsubscribe(10, 100);
  Expect(
      tracker.IsRequested(StreamDemand::RawFisheye),
      "raw SDK stream should remain requested while one topic is subscribed");

  tracker.Unsubscribe(11, 100);
  tracker.Unsubscribe(11, 100);
  Expect(
      !tracker.IsRequested(StreamDemand::RawFisheye),
      "last raw topic unsubscribe should stop SDK stream without underflow");
}

void TestDepthAndDisparityHaveIndependentDemand() {
  StreamDemandTracker tracker;
  tracker.RegisterChannel(20, "/orbvi/depth/image");
  tracker.RegisterChannel(21, "/orbvi/disparity/image");
  tracker.RegisterChannel(22, "/orbvi/depth/panorama");
  tracker.RegisterChannel(23, "/orbvi/depth/front/image");
  tracker.RegisterChannel(24, "/orbvi/disparity/rear/image");
  tracker.RegisterChannel(25, "/orbvi/depth/points");

  tracker.Subscribe(20, 100);
  tracker.Subscribe(21, 100);
  tracker.Subscribe(22, 100);
  tracker.Subscribe(23, 100);
  tracker.Subscribe(24, 100);
  tracker.Subscribe(25, 100);
  Expect(
      tracker.SubscriberCount(StreamDemand::Depth) == 4,
      "depth map, panorama and visual cloud should share the SDK depth generator");
  Expect(
      tracker.SubscriberCount(StreamDemand::Disparity) == 2,
      "disparity topic should request the SDK disparity stream");

  tracker.Unsubscribe(20, 100);
  Expect(
      tracker.IsRequested(StreamDemand::Depth),
      "depth generator should remain active for the panorama");
  tracker.Unsubscribe(22, 100);
  tracker.Unsubscribe(23, 100);
  Expect(tracker.IsRequested(StreamDemand::Depth),
         "visual cloud alone should keep the depth subscription active");
  tracker.Unsubscribe(25, 100);
  Expect(
      !tracker.IsRequested(StreamDemand::Depth),
      "depth generator should stop when only disparity remains");
  Expect(
      tracker.IsRequested(StreamDemand::Disparity),
      "disparity stream should remain active independently");
  tracker.Unsubscribe(21, 100);
  tracker.Unsubscribe(24, 100);
  Expect(
      !tracker.IsRequested(StreamDemand::Disparity),
      "disparity stream should stop after its topic is unsubscribed");
}

void TestRegisteredCloudDemandIsIndependentAndReleased() {
  StreamDemandTracker tracker;
  tracker.RegisterChannel(60, "/orbvi/lidar/registered/points");
  tracker.RegisterChannel(61, "/orbvi/lidar/points");
  tracker.RegisterChannel(62, "/orbvi/depth/points");
  tracker.Subscribe(60, 100);
  tracker.Subscribe(60, 200);
  Expect(tracker.IsRequested(StreamDemand::RegisteredCloud) &&
             !tracker.IsRequested(StreamDemand::LidarPointCloud) &&
             !tracker.IsRequested(StreamDemand::Depth),
         "registered RGB must request only its own SDK stream");
  tracker.Subscribe(61, 100);
  tracker.Subscribe(62, 100);
  tracker.Unsubscribe(60, 100);
  Expect(tracker.IsRequested(StreamDemand::RegisteredCloud),
         "another panel must keep registered RGB active");
  tracker.Unsubscribe(60, 200);
  Expect(!tracker.IsRequested(StreamDemand::RegisteredCloud) &&
             tracker.IsRequested(StreamDemand::LidarPointCloud) &&
             tracker.IsRequested(StreamDemand::Depth),
         "closing the dense view must release only registered RGB");
  tracker.Subscribe(60, 100);
  tracker.ClearSubscriptions();
  Expect(!tracker.IsRequested(StreamDemand::RegisteredCloud),
         "disconnect must clear registered RGB demand");
}

void TestBevTopicRequestsOnlyBevStream() {
  StreamDemandTracker tracker;
  tracker.RegisterChannel(23, "/orbvi/bev/image/compressed");

  tracker.Subscribe(23, 100);
  Expect(
      tracker.IsRequested(StreamDemand::BevDisplay),
      "BEV image subscribers should request the board BEV stream");
  Expect(
      !tracker.IsRequested(StreamDemand::PanoDisplay),
      "BEV image subscribers must not start panorama delivery");

  tracker.Unsubscribe(23, 100);
  Expect(
      !tracker.IsRequested(StreamDemand::BevDisplay),
      "BEV stream should stop after its topic is unsubscribed");
}

void TestUnknownChannelCallbacksAreIgnored() {
  StreamDemandTracker tracker;
  tracker.Subscribe(999, 100);
  tracker.Unsubscribe(999, 100);
  Expect(
      !tracker.IsRequested(StreamDemand::Imu),
      "unknown Foxglove channels must not affect SDK demand");
}

void TestClientSubscriptionLifecycleDoesNotLeakRawDemand() {
  StreamDemandTracker tracker;
  tracker.RegisterChannel(30, "/orbvi/raw/camera_3/image/compressed");

  tracker.Subscribe(30, 100);
  tracker.Subscribe(30, 100);
  tracker.Subscribe(30, 200);
  Expect(
      tracker.SubscriberCount(StreamDemand::RawFisheye) == 2,
      "duplicate callbacks from one client must not inflate raw demand");

  tracker.Unsubscribe(30, 100);
  Expect(
      tracker.IsRequested(StreamDemand::RawFisheye),
      "another client's raw subscription must remain active");

  tracker.Unsubscribe(30, 200);
  Expect(
      !tracker.IsRequested(StreamDemand::RawFisheye),
      "removing the last raw panel must release raw demand");

  tracker.Subscribe(30, 300);
  tracker.ClearSubscriptions();
  Expect(
      !tracker.IsRequested(StreamDemand::RawFisheye),
      "disconnecting the last Foxglove client must clear stale raw demand");
}

}  // namespace

int main() {
  TestResolvedRawTopicsShareDemandWithoutGuessingIdentity();
  TestControlTopicsDoNotRequestSdkStreams();
  TestPoseStreamsHaveIndependentDemand();
  TestSdkStreamLivesUntilItsLastTopicSubscriberLeaves();
  TestDepthAndDisparityHaveIndependentDemand();
  TestRegisteredCloudDemandIsIndependentAndReleased();
  TestBevTopicRequestsOnlyBevStream();
  TestUnknownChannelCallbacksAreIgnored();
  TestClientSubscriptionLifecycleDoesNotLeakRawDemand();
  return 0;
}
