#include "../../../Plugins/NativeXr/Source/XREnabledFeatures.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace
{
    using Features = std::vector<std::string>;

    // What NativeXr passes as the on-demand features (trySetFeaturePointCloudEnabled, trySetMeshDetectorEnabled,
    // updateWorldTrackingState).
    const Features OnDemandFeatures{"bjsfeature-points", "mesh-detection", "plane-detection"};

    // An ARCore-like backend: no mesh detection.
    const Features SupportedWithoutMeshes{
        "viewer", "unbounded", "hit-test", "anchors", "plane-detection", "image-tracking", "bjsfeature-points"};

    // An ARKit-like backend on a device with scene reconstruction.
    const Features SupportedWithMeshes{
        "viewer", "unbounded", "hit-test", "anchors", "plane-detection", "image-tracking", "bjsfeature-points", "mesh-detection"};
}

TEST(NativeXrEnabledFeatures, ListsSupportedRequestedFeaturesInRequestOrder)
{
    const auto enabledFeatures = Babylon::Plugins::ResolveXREnabledFeatures(
        {"hit-test", "viewer"}, {"anchors", "unbounded"}, SupportedWithoutMeshes, {});

    EXPECT_EQ(enabledFeatures, (Features{"hit-test", "viewer", "anchors", "unbounded"}));
}

TEST(NativeXrEnabledFeatures, LeavesOutUnsupportedAndUnknownOptionalFeatures)
{
    const auto enabledFeatures = Babylon::Plugins::ResolveXREnabledFeatures(
        {}, {"local-floor", "hand-tracking", "not-a-feature", "image-tracking", "layers"}, SupportedWithoutMeshes, {});

    EXPECT_EQ(enabledFeatures, (Features{"image-tracking"}));
}

TEST(NativeXrEnabledFeatures, LeavesOutUnsupportedAndUnknownRequiredFeatures)
{
    // Babylon.js requests features as required by default, so an unsupported required feature must not fail the
    // request; it is simply not enabled.
    const auto enabledFeatures = Babylon::Plugins::ResolveXREnabledFeatures(
        {"depth-sensing", "hit-test", "not-a-feature"}, {}, SupportedWithoutMeshes, {});

    EXPECT_EQ(enabledFeatures, (Features{"hit-test"}));
}

TEST(NativeXrEnabledFeatures, DeduplicatesAcrossAndWithinLists)
{
    const auto enabledFeatures = Babylon::Plugins::ResolveXREnabledFeatures(
        {"anchors", "anchors", "depth-sensing"},
        {"anchors", "hit-test", "hit-test", "depth-sensing"},
        SupportedWithoutMeshes,
        {});

    EXPECT_EQ(enabledFeatures, (Features{"anchors", "hit-test"}));
}

TEST(NativeXrEnabledFeatures, ListsSupportedOnDemandFeaturesWithoutARequest)
{
    const auto withoutMeshes = Babylon::Plugins::ResolveXREnabledFeatures({}, {"hit-test"}, SupportedWithoutMeshes, OnDemandFeatures);
    EXPECT_EQ(withoutMeshes, (Features{"hit-test", "bjsfeature-points", "plane-detection"}));

    const auto withMeshes = Babylon::Plugins::ResolveXREnabledFeatures({}, {"hit-test"}, SupportedWithMeshes, OnDemandFeatures);
    EXPECT_EQ(withMeshes, (Features{"hit-test", "bjsfeature-points", "mesh-detection", "plane-detection"}));
}

TEST(NativeXrEnabledFeatures, LeavesOutUnsupportedOnDemandFeaturesEvenWhenRequired)
{
    const auto enabledFeatures = Babylon::Plugins::ResolveXREnabledFeatures({"mesh-detection"}, {}, SupportedWithoutMeshes, OnDemandFeatures);

    EXPECT_EQ(enabledFeatures, (Features{"bjsfeature-points", "plane-detection"}));
}

TEST(NativeXrEnabledFeatures, ListsRequestedOnDemandFeaturesOnce)
{
    const auto enabledFeatures = Babylon::Plugins::ResolveXREnabledFeatures(
        {"plane-detection"}, {"mesh-detection", "bjsfeature-points"}, SupportedWithMeshes, OnDemandFeatures);

    EXPECT_EQ(enabledFeatures, (Features{"plane-detection", "mesh-detection", "bjsfeature-points"}));
}

TEST(NativeXrEnabledFeatures, UnsupportedSessionTypeListsNothing)
{
    // Backends report no features for session types they don't implement.
    const auto enabledFeatures = Babylon::Plugins::ResolveXREnabledFeatures(
        {"viewer"}, {"hit-test", "plane-detection"}, {}, OnDemandFeatures);

    EXPECT_TRUE(enabledFeatures.empty());
}
