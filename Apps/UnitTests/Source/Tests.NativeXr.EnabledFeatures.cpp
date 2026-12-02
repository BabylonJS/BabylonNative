#include "../../../Plugins/NativeXr/Source/XREnabledFeatures.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

namespace
{
    using Features = std::vector<std::string>;

    // What NativeXr passes as the on-demand features: served on every session (requestHitTestSource, createAnchor) or
    // turned on during it (trySetFeaturePointCloudEnabled, trySetMeshDetectorEnabled, updateWorldTrackingState).
    const Features OnDemandFeatures{"hit-test", "anchors", "bjsfeature-points", "mesh-detection", "plane-detection"};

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
    // A session created without features still serves hit tests and anchors, so an application that starts using
    // them later finds them listed.
    const auto withoutMeshes = Babylon::Plugins::ResolveXREnabledFeatures({}, {}, SupportedWithoutMeshes, OnDemandFeatures);
    EXPECT_EQ(withoutMeshes, (Features{"hit-test", "anchors", "bjsfeature-points", "plane-detection"}));

    const auto withMeshes = Babylon::Plugins::ResolveXREnabledFeatures({}, {"viewer"}, SupportedWithMeshes, OnDemandFeatures);
    EXPECT_EQ(withMeshes, (Features{"viewer", "hit-test", "anchors", "bjsfeature-points", "mesh-detection", "plane-detection"}));
}

TEST(NativeXrEnabledFeatures, ListsImageTrackingOnlyWhenRequested)
{
    // The images to track are given when the session is created, so image tracking cannot start later.
    const auto notRequested = Babylon::Plugins::ResolveXREnabledFeatures({}, {}, SupportedWithoutMeshes, OnDemandFeatures);
    EXPECT_EQ(std::count(notRequested.begin(), notRequested.end(), "image-tracking"), 0);

    const auto requested = Babylon::Plugins::ResolveXREnabledFeatures({}, {"image-tracking"}, SupportedWithoutMeshes, OnDemandFeatures);
    EXPECT_EQ(requested, (Features{"image-tracking", "hit-test", "anchors", "bjsfeature-points", "plane-detection"}));
}

TEST(NativeXrEnabledFeatures, LeavesOutUnsupportedOnDemandFeaturesEvenWhenRequired)
{
    const auto withoutMeshes = Babylon::Plugins::ResolveXREnabledFeatures({"mesh-detection"}, {}, SupportedWithoutMeshes, OnDemandFeatures);
    EXPECT_EQ(withoutMeshes, (Features{"hit-test", "anchors", "bjsfeature-points", "plane-detection"}));

    // A backend without hit testing or anchors lists neither, requested or not.
    const auto viewerOnly = Babylon::Plugins::ResolveXREnabledFeatures({"anchors"}, {"hit-test"}, {"viewer", "plane-detection"}, OnDemandFeatures);
    EXPECT_EQ(viewerOnly, (Features{"plane-detection"}));
}

TEST(NativeXrEnabledFeatures, ListsRequestedOnDemandFeaturesOnce)
{
    const auto enabledFeatures = Babylon::Plugins::ResolveXREnabledFeatures(
        {"plane-detection", "anchors"}, {"mesh-detection", "bjsfeature-points", "hit-test"}, SupportedWithMeshes, OnDemandFeatures);

    EXPECT_EQ(enabledFeatures, (Features{"plane-detection", "anchors", "mesh-detection", "bjsfeature-points", "hit-test"}));
}

TEST(NativeXrEnabledFeatures, UnsupportedSessionTypeListsNothing)
{
    // Backends report no features for session types they don't implement.
    const auto enabledFeatures = Babylon::Plugins::ResolveXREnabledFeatures(
        {"viewer"}, {"hit-test", "plane-detection"}, {}, OnDemandFeatures);

    EXPECT_TRUE(enabledFeatures.empty());
}
