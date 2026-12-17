#include "WebSocket_Base.h"

#include <libsoup/soup.h>

#include <atomic>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>

namespace UrlLib
{
    class WebSocket::Impl : public ImplBase
    {
    public:
        Impl(const std::string& url, std::function<void()> onOpen, std::function<void(int, const std::string&)> onClose, std::function<void(const std::string&)> onMessage, std::function<void(const std::string&)> onError)
            : ImplBase{url, std::move(onOpen), std::move(onClose), std::move(onMessage), std::move(onError)}
            , m_context{g_main_context_new()}
            , m_loop{g_main_loop_new(m_context, false)}
            , m_cancellable{g_cancellable_new()}
        {
            if (m_context == nullptr || m_loop == nullptr || m_cancellable == nullptr)
            {
                throw std::runtime_error{"Failed to create WebSocket event loop"};
            }
        }

        ~Impl()
        {
            m_stopping = true;
            g_cancellable_cancel(m_cancellable);
            if (m_worker.joinable())
            {
                g_main_context_invoke(m_context, [](void* data) {
                    g_main_loop_quit(static_cast<Impl*>(data)->m_loop);
                    return G_SOURCE_REMOVE;
                }, this);
                m_worker.join();
            }
            g_object_unref(m_cancellable);
            g_main_loop_unref(m_loop);
            g_main_context_unref(m_context);
        }

        void Send(std::string message)
        {
            auto* data{new PendingSend{this, std::move(message)}};
            g_main_context_invoke_full(m_context, G_PRIORITY_DEFAULT, [](void* rawData) {
                auto* pending{static_cast<PendingSend*>(rawData)};
                if (!pending->Self->m_stopping && pending->Self->m_connection != nullptr)
                {
                    soup_websocket_connection_send_text(pending->Self->m_connection, pending->Message.c_str());
                }
                return G_SOURCE_REMOVE;
            }, data, [](void* rawData) {
                delete static_cast<PendingSend*>(rawData);
            });
        }

        void Open()
        {
            if (m_worker.joinable())
            {
                return;
            }
            m_worker = std::thread{[this] {
                Run();
            }};
        }

        void Close()
        {
            g_main_context_invoke(m_context, [](void* data) {
                auto* self{static_cast<Impl*>(data)};
                if (self->m_connection != nullptr)
                {
                    soup_websocket_connection_close(self->m_connection, 1000, nullptr);
                }
                else
                {
                    g_cancellable_cancel(self->m_cancellable);
                }
                return G_SOURCE_REMOVE;
            }, this);
        }

    private:
        struct PendingSend
        {
            Impl* Self{};
            std::string Message{};
        };

        static void Connected(GObject* source, GAsyncResult* result, void* data)
        {
            auto* self{static_cast<Impl*>(data)};
            GError* error{};
            self->m_connection = soup_session_websocket_connect_finish(SOUP_SESSION(source), result, &error);
            if (self->m_connection == nullptr)
            {
                const std::string message{error == nullptr ? "WebSocket connection failed" : error->message};
                if (error != nullptr)
                {
                    g_error_free(error);
                }
                self->Finish(1006, message, true);
                return;
            }

            g_signal_connect(self->m_connection, "message", G_CALLBACK(MessageReceived), self);
            g_signal_connect(self->m_connection, "error", G_CALLBACK(Error), self);
            g_signal_connect(self->m_connection, "closed", G_CALLBACK(Closed), self);
            self->m_onOpen();
        }

        static void MessageReceived(SoupWebsocketConnection*, SoupWebsocketDataType type, GBytes* message, void* data)
        {
            auto* self{static_cast<Impl*>(data)};
            if (type != SOUP_WEBSOCKET_DATA_TEXT)
            {
                return;
            }
            size_t size{};
            const auto* bytes{static_cast<const char*>(g_bytes_get_data(message, &size))};
            self->m_onMessage(size == 0 ? std::string{} : std::string{bytes, size});
        }

        static void Error(SoupWebsocketConnection*, GError* error, void* data)
        {
            auto* self{static_cast<Impl*>(data)};
            if (!self->m_errorFired.exchange(true))
            {
                self->m_onError(error == nullptr ? "WebSocket error" : error->message);
            }
        }

        static void Closed(SoupWebsocketConnection* connection, void* data)
        {
            auto* self{static_cast<Impl*>(data)};
            const unsigned short code{soup_websocket_connection_get_close_code(connection)};
            const char* closeData{soup_websocket_connection_get_close_data(connection)};
            self->Finish(code == 0 ? 1006 : code, closeData == nullptr ? "" : closeData, code == 0);
        }

        void Finish(int code, const std::string& reason, bool error)
        {
            if (m_closed.exchange(true))
            {
                return;
            }
            if (error && !m_errorFired.exchange(true))
            {
                m_onError(reason);
            }
            m_onClose(code, reason);
            g_main_loop_quit(m_loop);
        }

        void Run()
        {
            g_main_context_push_thread_default(m_context);
            m_session = soup_session_new();
            SoupMessage* message{soup_message_new("GET", m_url.c_str())};
            if (m_session == nullptr || message == nullptr)
            {
                if (message != nullptr)
                {
                    g_object_unref(message);
                }
                Finish(1006, "Invalid WebSocket URL", true);
            }
            else
            {
                soup_message_set_flags(message, SOUP_MESSAGE_NO_REDIRECT);
                soup_session_websocket_connect_async(m_session, message, nullptr, nullptr, G_PRIORITY_DEFAULT, m_cancellable, Connected, this);
                g_object_unref(message);
                g_main_loop_run(m_loop);
            }

            if (m_connection != nullptr)
            {
                g_object_unref(m_connection);
                m_connection = nullptr;
            }
            if (m_session != nullptr)
            {
                soup_session_abort(m_session);
                g_object_unref(m_session);
                m_session = nullptr;
            }
            g_main_context_pop_thread_default(m_context);
        }

        GMainContext* m_context{};
        GMainLoop* m_loop{};
        GCancellable* m_cancellable{};
        SoupSession* m_session{};
        SoupWebsocketConnection* m_connection{};
        std::thread m_worker{};
        std::atomic<bool> m_stopping{};
        std::atomic<bool> m_closed{};
        std::atomic<bool> m_errorFired{};
    };
}

#include "WebSocket_Shared.h"
