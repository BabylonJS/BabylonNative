#include <gtest/gtest.h>

#include <Babylon/Graphics/Device.h>

#include "DeviceImplTestAccess.h"

#import <QuartzCore/QuartzCore.h>

#include <gsl/util>

#include <atomic>

extern Babylon::Graphics::Configuration g_deviceConfig;

using CallerObject = Babylon::Graphics::ReleasedByCallerReports::CallerObject;

@interface DeallocTrackingMetalLayer : CAMetalLayer
@property(nonatomic, assign) std::atomic<bool>* deallocated;
@end

@implementation DeallocTrackingMetalLayer
- (void)dealloc
{
    if (self.deallocated != nullptr)
    {
        self.deallocated->store(true);
    }
#if !__has_feature(objc_arc)
    [super dealloc];
#endif
}
@end

namespace
{
    // Returns a layer owned by the caller (+1), like the CAMetalLayer a host hands to the device.
    CA::MetalLayer* CreateTrackedLayer(std::atomic<bool>& deallocated)
    {
        DeallocTrackingMetalLayer* layer = [[DeallocTrackingMetalLayer alloc] init];
        layer.deallocated = &deallocated;
#if __has_feature(objc_arc)
        return static_cast<CA::MetalLayer*>((__bridge_retained void*)layer);
#else
        return reinterpret_cast<CA::MetalLayer*>(layer);
#endif
    }

    // Changing a layer property opens an implicit Core Animation transaction, which keeps its own
    // reference on the layer until the run loop commits it. UnitTests has no run loop, so commit it
    // explicitly before checking whether a layer is still alive.
    void CommitImplicitTransaction()
    {
        [CATransaction flush];
    }

    void ReleaseLayer(CA::MetalLayer* layer)
    {
        layer->release();
        CommitImplicitTransaction();
    }

    void RenderFrame(Babylon::Graphics::Device& device)
    {
        @autoreleasepool
        {
            device.StartRenderingCurrentFrame();
            device.FinishRenderingCurrentFrame();
        }
        CommitImplicitTransaction();
    }
}

TEST(Device, KeepsMetalLayerAliveAfterCallerReleasesIt)
{
    Babylon::Graphics::ReleasedByCallerReports reports;
    std::atomic<bool> deallocated{false};
    @autoreleasepool
    {
        auto config = g_deviceConfig;
        config.Window = CreateTrackedLayer(deallocated);
        {
            Babylon::Graphics::Device device{config};
            ReleaseLayer(config.Window);
            EXPECT_FALSE(deallocated.load());
            EXPECT_EQ(reports.Total(), 0u);
        }
        EXPECT_EQ(reports.Count(CallerObject::Window), 1u);
    }
    CommitImplicitTransaction();
    EXPECT_TRUE(deallocated.load());
    EXPECT_EQ(reports.Total(), 1u);
}

TEST(Device, ReleasesReplacedMetalLayerAfterNextFrame)
{
    Babylon::Graphics::ReleasedByCallerReports reports;
    std::atomic<bool> firstDeallocated{false};
    std::atomic<bool> secondDeallocated{false};
    @autoreleasepool
    {
        // No window and no size selects bgfx's Noop renderer, so this runs without a GPU.
        Babylon::Graphics::Configuration config{};
        config.Device = g_deviceConfig.Device;
        Babylon::Graphics::Device device{config};

        auto* first = CreateTrackedLayer(firstDeallocated);
        device.UpdateWindow(first);
        ReleaseLayer(first);
        RenderFrame(device);
        ASSERT_FALSE(firstDeallocated.load());

        auto* second = CreateTrackedLayer(secondDeallocated);
        device.UpdateWindow(second);
        ReleaseLayer(second);
        EXPECT_FALSE(firstDeallocated.load());
        EXPECT_FALSE(secondDeallocated.load());

        RenderFrame(device);
        EXPECT_TRUE(firstDeallocated.load());
        EXPECT_FALSE(secondDeallocated.load());
        EXPECT_EQ(reports.Count(CallerObject::Window), 1u);
    }
    CommitImplicitTransaction();
    EXPECT_TRUE(secondDeallocated.load());
    EXPECT_EQ(reports.Count(CallerObject::Window), 2u);
    EXPECT_EQ(reports.Total(), 2u);
}

TEST(Device, DoesNotReportMetalLayersTheCallerKeeps)
{
    Babylon::Graphics::ReleasedByCallerReports reports;
    std::atomic<bool> firstDeallocated{false};
    std::atomic<bool> secondDeallocated{false};
    auto* first = CreateTrackedLayer(firstDeallocated);
    auto* second = CreateTrackedLayer(secondDeallocated);
    @autoreleasepool
    {
        // No window and no size selects bgfx's Noop renderer, so this runs without a GPU.
        Babylon::Graphics::Configuration config{};
        config.Device = g_deviceConfig.Device;
        Babylon::Graphics::Device device{config};

        device.UpdateWindow(first);
        RenderFrame(device);
        device.UpdateWindow(second);
        RenderFrame(device);
        RenderFrame(device);
    }
    CommitImplicitTransaction();
    EXPECT_EQ(reports.Total(), 0u);

    ReleaseLayer(first);
    ReleaseLayer(second);
    EXPECT_TRUE(firstDeallocated.load());
    EXPECT_TRUE(secondDeallocated.load());
}

TEST(Device, RendersToMetalLayerReleasedAfterConstruction)
{
    // Releasing the layer breaks the lifetime contract, so this collects the report instead of
    // asserting. It doesn't check the count: the Metal renderer's drawables may still reference the
    // layer when the device drops its own reference, which hides the misuse.
    Babylon::Graphics::ReleasedByCallerReports reports;
    std::atomic<bool> deallocated{false};
    @autoreleasepool
    {
        auto config = g_deviceConfig;

        // Builds with the Noop Metal device leave g_deviceConfig.Device unset, so create the
        // system device here to run this test there as well.
        MTL::Device* ownedDevice = nullptr;
        if (config.Device == nullptr)
        {
            ownedDevice = MTL::CreateSystemDefaultDevice();
            if (ownedDevice == nullptr)
            {
                GTEST_SKIP() << "Rendering to a CAMetalLayer needs a Metal device";
            }
            config.Device = ownedDevice;
        }
        const auto releaseDevice = gsl::finally([ownedDevice] {
            if (ownedDevice != nullptr)
            {
                ownedDevice->release();
            }
        });

        config.Window = CreateTrackedLayer(deallocated);
        config.Width = 32;
        config.Height = 24;
        {
            Babylon::Graphics::Device device{config};
            ReleaseLayer(config.Window);

            // The first frame executes the queued createFrameBuffer, which reads the layer.
            ASSERT_FALSE(deallocated.load());
            RenderFrame(device);
            RenderFrame(device);
            EXPECT_FALSE(deallocated.load());
        }
    }
    CommitImplicitTransaction();
    EXPECT_TRUE(deallocated.load());
}
