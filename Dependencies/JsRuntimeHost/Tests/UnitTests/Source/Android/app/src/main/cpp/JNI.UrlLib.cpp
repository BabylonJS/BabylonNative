#include <AndroidExtensions/Globals.h>

#include <android/log.h>
#include <gtest/gtest.h>
#include <jni.h>

#include <cstdlib>
#include <stdexcept>

namespace
{
    void SetTemporaryDirectory(JNIEnv* env, jobject context)
    {
        const jclass contextClass{env->GetObjectClass(context)};
        const jmethodID getCacheDir{env->GetMethodID(contextClass, "getCacheDir", "()Ljava/io/File;")};
        const jobject cacheDirectory{env->CallObjectMethod(context, getCacheDir)};
        const jclass fileClass{env->GetObjectClass(cacheDirectory)};
        const jmethodID getAbsolutePath{
            env->GetMethodID(fileClass, "getAbsolutePath", "()Ljava/lang/String;")};
        const auto path{static_cast<jstring>(env->CallObjectMethod(cacheDirectory, getAbsolutePath))};
        const char* characters{env->GetStringUTFChars(path, nullptr)};
        setenv("TMPDIR", characters, 1);
        env->ReleaseStringUTFChars(path, characters);
    }
}

extern "C" JNIEXPORT jint JNICALL
Java_com_jsruntimehost_unittests_Native_javaScriptTests(JNIEnv* env, jclass, jobject context)
{
    JavaVM* javaVM{};
    if (env->GetJavaVM(&javaVM) != JNI_OK)
    {
        throw std::runtime_error{"Failed to get Java VM"};
    }

    SetTemporaryDirectory(env, context);
    android::global::Initialize(javaVM, context);
    testing::InitGoogleTest();
    const int testCount{testing::UnitTest::GetInstance()->total_test_count()};
    __android_log_print(ANDROID_LOG_INFO, "UrlLibTests", "Running %d tests", testCount);
    if (testCount == 0)
    {
        return -1;
    }
    return RUN_ALL_TESTS();
}
