#include <gtest/gtest.h>
#include "Helpers.h"

#include <dxgi1_4.h>
#include <winrt/base.h>

#include <cstring>
#include <stdexcept>

namespace Helpers
{
    Babylon::Graphics::TextureT CreateTexture(Babylon::Graphics::DeviceT device, uint32_t width, uint32_t height, uint32_t arraySize, bool renderTarget, uint32_t samples)
    {
        if (renderTarget || samples > 1)
        {
            throw std::runtime_error{"renderTarget / samples > 1 not implemented for D3D12"};
        }

        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Alignment = 0;
        desc.Width = width;
        desc.Height = height;
        desc.DepthOrArraySize = arraySize;
        desc.MipLevels = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.SampleDesc.Quality = 0;
        desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        desc.Flags = D3D12_RESOURCE_FLAG_NONE;

        D3D12_HEAP_PROPERTIES heapProps{};
        heapProps.Type = D3D12_HEAP_TYPE_DEFAULT;
        heapProps.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
        heapProps.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
        heapProps.CreationNodeMask = 1;
        heapProps.VisibleNodeMask = 1;

        ID3D12Resource* texture = nullptr;
        EXPECT_HRESULT_SUCCEEDED(device->CreateCommittedResource(
            &heapProps,
            D3D12_HEAP_FLAG_NONE,
            &desc,
            D3D12_RESOURCE_STATE_COMMON,
            nullptr,
            IID_PPV_ARGS(&texture)));

        return texture;
    }

    Babylon::Graphics::TextureT CreateOutputOnlyTexture(Babylon::Graphics::DeviceT device, uint32_t width, uint32_t height)
    {
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = width;
        desc.Height = height;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;

        D3D12_HEAP_PROPERTIES heapProps{};
        heapProps.Type = D3D12_HEAP_TYPE_DEFAULT;
        heapProps.CreationNodeMask = 1;
        heapProps.VisibleNodeMask = 1;

        ID3D12Resource* texture = nullptr;
        winrt::check_hresult(device->CreateCommittedResource(
            &heapProps,
            D3D12_HEAP_FLAG_NONE,
            &desc,
            D3D12_RESOURCE_STATE_COMMON,
            nullptr,
            IID_PPV_ARGS(&texture)));
        return texture;
    }

    void DestroyTexture(Babylon::Graphics::TextureT texture)
    {
        texture->Release();
    }

    Babylon::Graphics::TextureT CreateTextureArrayWithData(Babylon::Graphics::DeviceT, uint32_t, uint32_t, const Color*, uint32_t)
    {
        throw std::runtime_error{"CreateTextureArrayWithData not implemented for D3D12"};
    }

    std::vector<uint8_t> ReadPixels(const Babylon::Graphics::PlatformInfo& platformInfo, Babylon::Graphics::TextureT texture, uint32_t width, uint32_t height)
    {
        auto* device = platformInfo.Device;
        winrt::com_ptr<ID3D12CommandQueue> queue;
        UINT size = sizeof(ID3D12CommandQueue*);
        winrt::check_hresult(device->GetPrivateData(__uuidof(ID3D12CommandQueue), &size, queue.put()));

        const auto textureDesc = texture->GetDesc();
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
        UINT64 bufferSize{};
        device->GetCopyableFootprints(&textureDesc, 0, 1, 0, &footprint, nullptr, nullptr, &bufferSize);

        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_READBACK;
        heap.CreationNodeMask = 1;
        heap.VisibleNodeMask = 1;
        D3D12_RESOURCE_DESC buffer{};
        buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        buffer.Width = bufferSize;
        buffer.Height = 1;
        buffer.DepthOrArraySize = 1;
        buffer.MipLevels = 1;
        buffer.SampleDesc.Count = 1;
        buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        winrt::com_ptr<ID3D12Resource> staging;
        winrt::check_hresult(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer,
            D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(staging.put())));

        winrt::com_ptr<ID3D12CommandAllocator> allocator;
        winrt::check_hresult(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(allocator.put())));
        winrt::com_ptr<ID3D12GraphicsCommandList> list;
        winrt::check_hresult(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.get(), nullptr,
            IID_PPV_ARGS(list.put())));

        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource = texture;
        barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON;
        barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        list->ResourceBarrier(1, &barrier);
        D3D12_TEXTURE_COPY_LOCATION source{};
        source.pResource = texture;
        source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        D3D12_TEXTURE_COPY_LOCATION destination{};
        destination.pResource = staging.get();
        destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        destination.PlacedFootprint = footprint;
        list->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
        barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
        barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COMMON;
        list->ResourceBarrier(1, &barrier);
        winrt::check_hresult(list->Close());
        ID3D12CommandList* lists[] = {list.get()};
        queue->ExecuteCommandLists(1, lists);

        winrt::com_ptr<ID3D12Fence> fence;
        winrt::check_hresult(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(fence.put())));
        winrt::handle event{CreateEvent(nullptr, FALSE, FALSE, nullptr)};
        if (!event)
        {
            winrt::throw_last_error();
        }
        winrt::check_hresult(queue->Signal(fence.get(), 1));
        winrt::check_hresult(fence->SetEventOnCompletion(1, event.get()));
        if (WaitForSingleObject(event.get(), 30000) != WAIT_OBJECT_0)
        {
            throw std::runtime_error{"Timed out waiting for D3D12 texture readback"};
        }

        void* mapped{};
        D3D12_RANGE readRange{0, static_cast<SIZE_T>(bufferSize)};
        winrt::check_hresult(staging->Map(0, &readRange, &mapped));
        std::vector<uint8_t> pixels(static_cast<size_t>(width) * height * 4);
        const auto* sourceBytes = static_cast<const uint8_t*>(mapped) + footprint.Offset;
        for (uint32_t row = 0; row < height; ++row)
        {
            std::memcpy(pixels.data() + static_cast<size_t>(row) * width * 4,
                sourceBytes + static_cast<size_t>(row) * footprint.Footprint.RowPitch, static_cast<size_t>(width) * 4);
        }
        D3D12_RANGE writtenRange{0, 0};
        staging->Unmap(0, &writtenRange);
        return pixels;
    }

    Babylon::Graphics::DeviceT CreateDevice()
    {
        winrt::com_ptr<IDXGIFactory4> factory;
        winrt::check_hresult(CreateDXGIFactory1(IID_PPV_ARGS(factory.put())));

        winrt::com_ptr<IDXGIAdapter> warpAdapter;
        winrt::check_hresult(factory->EnumWarpAdapter(IID_PPV_ARGS(warpAdapter.put())));

        ID3D12Device* device = nullptr;
        winrt::check_hresult(D3D12CreateDevice(warpAdapter.get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)));

        return device;
    }

    void DestroyDevice(Babylon::Graphics::DeviceT device)
    {
        if (device != nullptr)
        {
            device->Release();
        }
    }
}
