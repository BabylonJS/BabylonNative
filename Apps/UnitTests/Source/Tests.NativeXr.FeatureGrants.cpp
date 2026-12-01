#include "../../../Plugins/NativeXr/Source/XRFeatureGrants.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace
{
    using Features = std::vector<std::string>;

    // What NativeXr passes as the on-demand features (trySetFeaturePointCloudEnabled, trySetMeshDetectorEnabled).
    const Features OnDemandFeatures{"bjsfeature-points", "mesh-detection"};

    // An ARCore-like backend: no mesh detection.
    const Features SupportedWithoutMeshes{
        "viewer", "unbounded", "hit-test", "anchors", "plane-detection", "image-tracking", "bjsfeature-points"};

    // An ARKit-like backend on a device with scene reconstruction.
    const Features SupportedWithMeshes{
        "viewer", "unbounded", "hit-test", "anchors", "plane-detection", "image-tracking", "bjsfeature-points", "mesh-detection"};
}

TEST(NativeXrFeatureGrants, GrantsSupportedRequestedFeaturesInRequestOrder)
{
    const auto grants = Babylon::Plugins::ResolveXRFeatureGrants(
        {"hit-test", "viewer"}, {"anchors", "unbounded"}, SupportedWithoutMeshes, {});

    EXPECT_EQ(grants.EnabledFeatures, (Features{"hit-test", "viewer", "anchors", "unbounded"}));
    EXPECT_TRUE(grants.UnsupportedRequiredFeatures.empty());
}

TEST(NativeXrFeatureGrants, LeavesOutUnsupportedAndUnknownOptionalFeatures)
{
    const auto grants = Babylon::Plugins::ResolveXRFeatureGrants(
        {}, {"local-floor", "hand-tracking", "not-a-feature", "plane-detection", "layers"}, SupportedWithoutMeshes, {});

    EXPECT_EQ(grants.EnabledFeatures, (Features{"plane-detection"}));
    EXPECT_TRUE(grants.UnsupportedRequiredFeatures.empty());
}

TEST(NativeXrFeatureGrants, ReportsUnsupportedAndUnknownRequiredFeatures)
{
    const auto grants = Babylon::Plugins::ResolveXRFeatureGrants(
        {"hit-test", "hand-tracking", "not-a-feature"}, {"anchors"}, SupportedWithoutMeshes, {});

    EXPECT_EQ(grants.UnsupportedRequiredFeatures, (Features{"hand-tracking", "not-a-feature"}));
}

TEST(NativeXrFeatureGrants, DeduplicatesAcrossAndWithinLists)
{
    const auto grants = Babylon::Plugins::ResolveXRFeatureGrants(
        {"anchors", "anchors", "depth-sensing", "depth-sensing"},
        {"anchors", "hit-test", "hit-test", "depth-sensing"},
        SupportedWithoutMeshes,
        {});

    EXPECT_EQ(grants.EnabledFeatures, (Features{"anchors", "hit-test"}));
    EXPECT_EQ(grants.UnsupportedRequiredFeatures, (Features{"depth-sensing"}));
}

TEST(NativeXrFeatureGrants, GrantsSupportedOnDemandFeaturesWithoutARequest)
{
    const auto withoutMeshes = Babylon::Plugins::ResolveXRFeatureGrants({}, {"hit-test"}, SupportedWithoutMeshes, OnDemandFeatures);
    EXPECT_EQ(withoutMeshes.EnabledFeatures, (Features{"hit-test", "bjsfeature-points"}));

    const auto withMeshes = Babylon::Plugins::ResolveXRFeatureGrants({}, {"hit-test"}, SupportedWithMeshes, OnDemandFeatures);
    EXPECT_EQ(withMeshes.EnabledFeatures, (Features{"hit-test", "bjsfeature-points", "mesh-detection"}));
}

TEST(NativeXrFeatureGrants, OnDemandFeaturesDoNotExcuseUnsupportedRequiredFeatures)
{
    const auto grants = Babylon::Plugins::ResolveXRFeatureGrants({"mesh-detection"}, {}, SupportedWithoutMeshes, OnDemandFeatures);

    EXPECT_EQ(grants.UnsupportedRequiredFeatures, (Features{"mesh-detection"}));
    EXPECT_EQ(grants.EnabledFeatures, (Features{"bjsfeature-points"}));
}

TEST(NativeXrFeatureGrants, RequestedOnDemandFeaturesAreGrantedOnce)
{
    const auto grants = Babylon::Plugins::ResolveXRFeatureGrants(
        {"bjsfeature-points"}, {"mesh-detection"}, SupportedWithMeshes, OnDemandFeatures);

    EXPECT_EQ(grants.EnabledFeatures, (Features{"bjsfeature-points", "mesh-detection"}));
    EXPECT_TRUE(grants.UnsupportedRequiredFeatures.empty());
}

TEST(NativeXrFeatureGrants, UnsupportedSessionTypeGrantsNothing)
{
    // Backends report no features for session types they don't implement.
    const auto withoutRequired = Babylon::Plugins::ResolveXRFeatureGrants({}, {"viewer", "hit-test"}, {}, OnDemandFeatures);
    EXPECT_TRUE(withoutRequired.EnabledFeatures.empty());
    EXPECT_TRUE(withoutRequired.UnsupportedRequiredFeatures.empty());

    const auto withRequired = Babylon::Plugins::ResolveXRFeatureGrants({"viewer"}, {}, {}, OnDemandFeatures);
    EXPECT_EQ(withRequired.UnsupportedRequiredFeatures, (Features{"viewer"}));
}
