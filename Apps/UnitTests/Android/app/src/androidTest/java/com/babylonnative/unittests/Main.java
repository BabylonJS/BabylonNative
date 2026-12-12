package com.babylonnative.unittests;

import android.content.Context;

import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;

import org.junit.Test;
import org.junit.runner.RunWith;

import static org.junit.Assert.assertEquals;

@RunWith(AndroidJUnit4.class)
public class Main {
    @Test
    public void nativeTests() {
        Context appContext = InstrumentationRegistry.getInstrumentation().getTargetContext();
        assertEquals("com.babylonnative.unittests", appContext.getPackageName());

        assertEquals(0, Native.runTests(appContext));
    }
}
