#include <Babylon/Graphics/RendererType.h>
#include <Babylon/Graphics/Texture.h>
#include "DeviceImpl.h"

#include <winrt/base.h>

namespace
{
    constexpr GUID NativeTextureOwnerStoreGuid{
        0xaaf94066, 0x5d1f, 0x496a, {0xa8, 0x90, 0x76, 0xce, 0xf6, 0xaa, 0x85, 0xe7}};

    class NativeTextureOwnerToken final : public IUnknown
    {
    public:
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override
        {
            if (object == nullptr)
            {
                return E_POINTER;
            }
            if (!IsEqualIID(iid, __uuidof(IUnknown)))
            {
                *object = nullptr;
                return E_NOINTERFACE;
            }
            *object = static_cast<IUnknown*>(this);
            AddRef();
            return S_OK;
        }

        ULONG STDMETHODCALLTYPE AddRef() override
        {
            return ++m_references;
        }

        ULONG STDMETHODCALLTYPE Release() override
        {
            const auto references = --m_references;
            if (references == 0)
            {
                delete this;
            }
            return references;
        }

        Babylon::Graphics::NativeTextureOwnerStore::Entry Add(std::shared_ptr<void> owner)
        {
            std::scoped_lock lock{m_mutex};
            const auto entry = ++m_nextEntry;
            m_owners.emplace(entry, std::move(owner));
            return entry;
        }

        void Remove(Babylon::Graphics::NativeTextureOwnerStore::Entry entry)
        {
            std::scoped_lock lock{m_mutex};
            m_owners.erase(entry);
        }

    private:
        std::atomic_ulong m_references{1};
        std::mutex m_mutex{};
        Babylon::Graphics::NativeTextureOwnerStore::Entry m_nextEntry{};
        std::unordered_map<Babylon::Graphics::NativeTextureOwnerStore::Entry, std::shared_ptr<void>> m_owners{};
    };

    class D3D12NativeTextureOwnerStore final : public Babylon::Graphics::NativeTextureOwnerStore
    {
    public:
        explicit D3D12NativeTextureOwnerStore(ID3D12CommandQueue& queue)
        {
            m_token.attach(new NativeTextureOwnerToken{});
            winrt::check_hresult(queue.SetPrivateDataInterface(NativeTextureOwnerStoreGuid, m_token.get()));
        }

        Entry Add(std::shared_ptr<void> owner) override
        {
            return m_token->Add(std::move(owner));
        }

        void Remove(Entry entry) override
        {
            m_token->Remove(entry);
        }

    private:
        winrt::com_ptr<NativeTextureOwnerToken> m_token{};
    };
}

namespace Babylon::Graphics
{
    const bgfx::RendererType::Enum DeviceImpl::s_bgfxRenderType = bgfx::RendererType::Direct3D12;

    std::unique_ptr<NativeTextureOwnerStore> DeviceImpl::CreateNativeTextureOwnerStore()
    {
        if (bgfx::getRendererType() != bgfx::RendererType::Direct3D12)
        {
            return {};
        }

        const auto* internalData = bgfx::getInternalData();
        auto* queue = static_cast<ID3D12CommandQueue*>(internalData->queue);
        winrt::check_pointer(queue);
        return std::make_unique<D3D12NativeTextureOwnerStore>(*queue);
    }

    PlatformInfo DeviceImpl::GetPlatformInfo() const
    {
        return {static_cast<DeviceT>(bgfx::getInternalData()->context)};
    }

    void DeviceImpl::RetainDevice(DeviceT device)
    {
        if (device != nullptr)
        {
            device->AddRef();
        }
    }

    bool DeviceImpl::ReleaseDevice(DeviceT device)
    {
        // COM counts only overcount (child objects and shared devices hold references), so 0
        // means the device's reference was the last one.
        return device != nullptr && device->Release() == 0;
    }

    void DeviceImpl::ResizeRenderSurface(WindowT /*window*/, uint32_t /*width*/, uint32_t /*height*/)
    {
        // No-op: the swap chain size is managed elsewhere on this platform.
    }
}
