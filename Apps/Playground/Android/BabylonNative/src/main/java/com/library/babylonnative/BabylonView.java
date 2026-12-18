package com.library.babylonnative;

import android.content.Context;
import android.graphics.Canvas;
import android.view.MotionEvent;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.widget.FrameLayout;

import com.babylonjs.embedding.BabylonNative;

/**
 * Playground View built on {@link BabylonNative}. Borrows a Runtime handle
 * from the host (which owns the Runtime's lifetime); this class owns only
 * the View handle, mirroring the Surface lifecycle: attach in
 * {@code surfaceCreated}, resize in {@code surfaceChanged}, detach in
 * {@code surfaceDestroyed}.
 *
 * <p>Sizes and coordinates passed to native are physical pixels, except for
 * the mobile test surface's density-independent reference dimensions.
 *
 * <p>The host Activity owns process-wide {@code setContext} /
 * {@code setCurrentActivity} / {@code pause} / {@code resume} /
 * {@code requestPermissionsResult} (see {@code PlaygroundActivity}). The
 * Runtime auto-subscribes to pause/resume on creation, so there is no
 * per-view pause/resume.
 */
public class BabylonView extends FrameLayout implements SurfaceHolder.Callback2, View.OnTouchListener {
    private static final FrameLayout.LayoutParams childViewLayoutParams =
            new FrameLayout.LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.MATCH_PARENT);

    private final SurfaceView primarySurfaceView;
    private final SurfaceView xrSurfaceView;

    /** Runtime handle borrowed from the host. Not owned by this view. */
    private final long mRuntimeHandle;

    /** Native View handle (0 if not attached). Owned by this view. */
    private long mViewHandle = 0;
    private int mTestWidth = 0;
    private int mTestHeight = 0;
    private static native void resizeTestSurface(long viewHandle, int width, int height);

    /** Current surface-buffer size in physical pixels (0 until surfaceChanged). */
    private int mSurfaceWidth = 0;
    private int mSurfaceHeight = 0;

    public BabylonView(Context context, long runtimeHandle) {
        super(context);
        mRuntimeHandle = runtimeHandle;

        this.primarySurfaceView = new SurfaceView(context);
        this.primarySurfaceView.setLayoutParams(BabylonView.childViewLayoutParams);
        this.primarySurfaceView.getHolder().addCallback(this);
        this.addView(this.primarySurfaceView);

        setOnTouchListener(this);

        this.xrSurfaceView = new SurfaceView(context);
        this.xrSurfaceView.setLayoutParams(childViewLayoutParams);
        this.xrSurfaceView.getHolder().addCallback(new SurfaceHolder.Callback() {
            @Override
            public void surfaceCreated(SurfaceHolder holder) {
                // surfaceChanged is also called when the surface is created, so just do all the handling there
            }

            @Override
            public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
                BabylonNative.runtimeSetXrSurface(mRuntimeHandle, holder.getSurface());
            }

            @Override
            public void surfaceDestroyed(SurfaceHolder holder) {
                BabylonNative.runtimeSetXrSurface(mRuntimeHandle, null);
            }
        });
        this.xrSurfaceView.setVisibility(View.INVISIBLE);
        this.addView(this.xrSurfaceView);

        setWillNotDraw(false);
    }

    public void setRenderSize(int width, int height) {
        mTestWidth = width;
        mTestHeight = height;
        this.primarySurfaceView.getHolder().setFixedSize(width, height);
    }

    private void resizeSurface(int width, int height) {
        if (mTestWidth > 0) {
            // Reference dimensions are independent of Android display density.
            resizeTestSurface(mViewHandle, mTestWidth, mTestHeight);
        } else {
            BabylonNative.viewResize(mViewHandle, width, height);
        }
    }

    /**
     * Fixes the render surface size in physical pixels, independent of the
     * view layout (the compositor scales it to fit). Must be called on the
     * UI thread.
     */
    public void setSurfaceSize(int width, int height) {
        this.primarySurfaceView.getHolder().setFixedSize(width, height);
    }

    /**
     * This method is part of the SurfaceHolder.Callback interface, and is
     * not normally called or subclassed by clients of BabylonView.
     */
    public void surfaceCreated(SurfaceHolder holder) {
        mViewHandle = BabylonNative.viewAttach(mRuntimeHandle, holder.getSurface());
        if (mTestWidth > 0) {
            resizeSurface(mTestWidth, mTestHeight);
        }
    }

    /**
     * This method is part of the SurfaceHolder.Callback interface, and is
     * not normally called or subclassed by clients of BabylonView.
     */
    public void surfaceDestroyed(SurfaceHolder holder) {
        if (mViewHandle != 0) {
            BabylonNative.viewDetach(mViewHandle);
            mViewHandle = 0;
        }
    }

    /**
     * This method is part of the SurfaceHolder.Callback interface, and is
     * not normally called or subclassed by clients of BabylonView.
     */
    public void surfaceChanged(SurfaceHolder holder, int format, int w, int h) {
        mSurfaceWidth = w;
        mSurfaceHeight = h;
        if (mViewHandle != 0) {
            resizeSurface(w, h);
        }
    }

    @Override
    public boolean onTouch(View v, MotionEvent event) {
        if (mViewHandle == 0) {
            return false;
        }

        // The surface buffer may be a fixed size (setSurfaceSize) scaled to the view's layout
        // size, so map view coordinates into surface-buffer pixels.
        float scaleX = mSurfaceWidth > 0 && getWidth() > 0 ? (float) mSurfaceWidth / getWidth() : 1.0f;
        float scaleY = mSurfaceHeight > 0 && getHeight() > 0 ? (float) mSurfaceHeight / getHeight() : 1.0f;

        int pointerId = event.getPointerId(event.getActionIndex());
        float x = event.getX(event.getActionIndex()) * scaleX;
        float y = event.getY(event.getActionIndex()) * scaleY;

        switch (event.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_POINTER_DOWN:
                BabylonNative.viewPointerDown(mViewHandle, pointerId, x, y);
                break;
            case MotionEvent.ACTION_MOVE:
                BabylonNative.viewPointerMove(mViewHandle, pointerId, x, y);
                break;
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_POINTER_UP:
                BabylonNative.viewPointerUp(mViewHandle, pointerId, x, y);
                break;
        }
        return true;
    }

    /**
     * This method is part of the SurfaceHolder.Callback2 interface, and is
     * not normally called or subclassed by clients of BabylonView.
     */
    @Deprecated
    @Override
    public void surfaceRedrawNeeded(SurfaceHolder holder) {
        // Redraw happens in the bgfx thread. No need to handle it here.
    }

    @Override
    protected void onDraw(Canvas canvas) {
        if (BabylonNative.runtimeIsXrActive(mRuntimeHandle)) {
            this.xrSurfaceView.setVisibility(View.VISIBLE);
        } else {
            this.xrSurfaceView.setVisibility(View.INVISIBLE);
        }

        if (mViewHandle != 0) {
            BabylonNative.viewRenderFrame(mViewHandle);
        }
        invalidate();
    }
}
