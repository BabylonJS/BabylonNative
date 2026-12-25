package com.babylonnative.unittests;

import android.content.Context;

public class Native {
    static {
        System.loadLibrary("BabylonNativeUnitTestsJNI");
    }

    public static native int runTests(Context context);
}
