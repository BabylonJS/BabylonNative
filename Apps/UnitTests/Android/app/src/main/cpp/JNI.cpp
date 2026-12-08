#include <jni.h>
#include <android/log.h>
#include <AndroidExtensions/Globals.h>
#include <Babylon/DebugTrace.h>
#include <Babylon/StandardStreamLogger.h>
#include <gtest/gtest.h>

#include <cstdio>
#include <stdexcept>

extern "C" JNIEXPORT jint JNICALL
Java_com_babylonnative_unittests_Native_runTests(JNIEnv* env, jclass, jobject context)
{
    JavaVM* javaVM{};
    if (env->GetJavaVM(&javaVM) != JNI_OK)
    {
        throw std::runtime_error{"Failed to get Java VM"};
    }

    if (!Babylon::StandardStreamLogger::Start())
    {
        __android_log_write(ANDROID_LOG_ERROR, "BabylonNativeUnitTests", "Failed to start standard-stream forwarding.");
        return -1;
    }

    android::global::Initialize(javaVM, context);

    Babylon::DebugTrace::EnableDebugTrace(true);
    Babylon::DebugTrace::SetTraceOutput([](const char* trace) {
        std::printf("%s\n", trace);
        std::fflush(stdout);
    });

    int argc = 1;
    char arg0[] = "BabylonNativeUnitTests";
    char* argv[] = {arg0, nullptr};
    ::testing::InitGoogleTest(&argc, argv);
    const int testResult = RUN_ALL_TESTS();

    const bool loggerStopped = Babylon::StandardStreamLogger::Stop();
    if (!loggerStopped)
    {
        __android_log_write(ANDROID_LOG_ERROR, "BabylonNativeUnitTests",
            "Failed to stop standard-stream forwarding (restore or drain timeout).");
    }

    return loggerStopped ? testResult : -1;
}
