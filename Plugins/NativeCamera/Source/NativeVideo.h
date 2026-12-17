#pragma once
#include <napi/napi.h>
#include "CameraDevice.h"
#include "MediaStream.h"
#include <Babylon/Graphics/DeviceContext.h>
#include <Babylon/JsRuntimeScheduler.h>
#include <algorithm>
#include <memory>
#include <unordered_map>
#include <vector>

namespace Babylon::Plugins
{
    // NativeVideo provides a polyfill for the HTMLVideoElement which is used in conjunction with a MediaStream object to
    // pull frames out of a camera and render them into the Babylon scene.
    class NativeVideo : public Napi::ObjectWrap<NativeVideo>
    {
    public:
        static void Initialize(Napi::Env& env);
        static Napi::Object New(const Napi::CallbackInfo& info);
        NativeVideo(const Napi::CallbackInfo& info);
        ~NativeVideo() = default;

        void UpdateTexture(Graphics::Texture& texture);

    private:
        struct EventListener
        {
            explicit EventListener(Napi::Function listener)
                : Callback{Napi::Persistent(listener)}
            {
            }

            Napi::FunctionReference Callback;
            bool Removed{};
        };

        void AddEventListener(const Napi::CallbackInfo& info);
        void RemoveEventListener(const Napi::CallbackInfo& info);
        void RaiseEvent(const char* eventType);
#ifdef BABYLON_NATIVE_NATIVECAMERA_TEST_HOOKS
        friend void NativeVideoRaiseEventForTest(Napi::Object video, const char* eventType);
#endif
        Napi::Value Play(const Napi::CallbackInfo& info);
        void Pause(const Napi::CallbackInfo& info);
        Napi::Value GetVideoWidth(const Napi::CallbackInfo& info);
        Napi::Value GetVideoHeight(const Napi::CallbackInfo& info);
        void SetAttribute(const Napi::CallbackInfo&);
        void RemoveAttribute(const Napi::CallbackInfo&);
        Napi::Value GetReadyState(const Napi::CallbackInfo& info);
        Napi::Value GetHaveCurrentData(const Napi::CallbackInfo& info);
        Napi::Value GetSrcObject(const Napi::CallbackInfo& info);
        void SetSrcObject(const Napi::CallbackInfo& info, const Napi::Value& value);

        JsRuntimeScheduler m_runtimeScheduler;
        std::unordered_map<std::string, std::vector<std::shared_ptr<EventListener>>> m_eventListeners{};

        bool m_isReady{false};

        bool m_IsPlaying{};

        Napi::ObjectReference m_streamObject{};
    };
}
