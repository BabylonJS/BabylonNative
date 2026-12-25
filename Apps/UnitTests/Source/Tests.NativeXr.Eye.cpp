#include "../../../Plugins/NativeXr/Source/Constants.h"

#include <gtest/gtest.h>

TEST(NativeXrEye, HandheldPrimaryViewRoundTripsToTheOnlyTexture)
{
    const auto eye = Babylon::XREye::IndexToEye(0, true);
    EXPECT_STREQ(eye, "none");
    EXPECT_EQ(Babylon::XREye::EyeToIndex(eye, true), 0u);
}

TEST(NativeXrEye, StereoAndObserverAssociationsKeepTheirTextureIndices)
{
    const char* eyes[] = {"left", "right", "none"};
    for (uint32_t i = 0; i < 3; ++i)
    {
        EXPECT_STREQ(Babylon::XREye::IndexToEye(i, false), eyes[i]);
        EXPECT_EQ(Babylon::XREye::EyeToIndex(eyes[i], false), i);
    }
    EXPECT_THROW(Babylon::XREye::IndexToEye(3, false), std::runtime_error);
    EXPECT_THROW(Babylon::XREye::EyeToIndex("unknown", true), std::runtime_error);
}
