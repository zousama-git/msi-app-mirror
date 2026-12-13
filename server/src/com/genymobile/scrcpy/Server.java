package com.genymobile.scrcpy;

import android.content.AttributionSource;
import android.content.Context;
import android.content.ContextWrapper;
import android.graphics.Rect;
import android.media.AudioFormat;
import android.media.AudioRecord;
import android.media.MediaCodec;
import android.media.MediaCodecInfo;
import android.media.MediaFormat;
import android.media.MediaRecorder;
import android.net.LocalServerSocket;
import android.net.LocalSocket;
import android.os.Build;
import android.os.Bundle;
import android.os.IBinder;
import android.os.Looper;
import android.os.Process;
import android.os.SystemClock;
import android.view.InputDevice;
import android.view.InputEvent;
import android.view.KeyCharacterMap;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.Surface;

import java.io.DataInputStream;
import java.io.DataOutputStream;
import java.io.EOFException;
import java.io.IOException;
import java.lang.reflect.Constructor;
import java.lang.reflect.Method;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.util.concurrent.atomic.AtomicBoolean;

/**
 * Low-latency scrcpy-compatible Android screen capture & raw input injection server.
 * Invoked via: CLASSPATH=/data/local/tmp/scrcpy-server.jar app_process / com.genymobile.scrcpy.Server [args...]
 *
 * Wire protocol:
 *  - Socket 1 (Video):
 *      1 byte dummy (0x00)
 *      64 bytes UTF-8 device model
 *      4 bytes codec ("h264") + 4 bytes width + 4 bytes height
 *      Stream of [8-byte ptsAndFlags][4-byte size][H.264 Annex-B packet]
 *  - Socket 2 (Control):
 *      scrcpy binary control protocol (KEYCODE=0, TEXT=1, TOUCH=2, SCROLL=3, BACK_OR_SCREEN_ON=4, ROTATE=11)
 */
public final class Server {
    private static final long PACKET_FLAG_CONFIG = 1L << 63;
    private static final long PACKET_FLAG_KEY_FRAME = 1L << 62;

    private static final int MSG_INJECT_KEYCODE = 0;
    private static final int MSG_INJECT_TEXT = 1;
    private static final int MSG_INJECT_TOUCH_EVENT = 2;
    private static final int MSG_INJECT_SCROLL_EVENT = 3;
    private static final int MSG_BACK_OR_SCREEN_ON = 4;
    private static final int MSG_SET_DISPLAY_POWER = 10;
    private static final int MSG_ROTATE_DEVICE = 11;
    private static final int MSG_REQUEST_KEYFRAME = 12;
    private static final int MSG_RESET_VIDEO = 17;

    private static volatile IBinder sBuiltInDisplayToken = null;
    private static volatile MediaCodec sActiveCodec = null;
    private static final AtomicBoolean VIDEO_RESET_REQUESTED = new AtomicBoolean(false);

    private static final int MAX_POINTERS = 16;

    private static final AtomicBoolean RUNNING = new AtomicBoolean(true);
    private static volatile int sVideoWidth = 1080;
    private static volatile int sVideoHeight = 2400;
    private static volatile int sDisplayWidth = 1080;
    private static volatile int sDisplayHeight = 2400;
    private static volatile int sMaxSize = 1920;

    private static Context sShellContext = null;

    private static final class FakeContext extends ContextWrapper {
        FakeContext(Context base) {
            super(base);
        }
        @Override
        public String getPackageName() {
            return "com.android.shell";
        }
        @Override
        public String getOpPackageName() {
            return "com.android.shell";
        }
        @Override
        public Context getApplicationContext() {
            return this;
        }
        @Override
        public AttributionSource getAttributionSource() {
            if (Build.VERSION.SDK_INT >= 31) {
                return new AttributionSource.Builder(Process.myUid())
                        .setPackageName("com.android.shell")
                        .build();
            }
            return super.getAttributionSource();
        }
    }

    private static synchronized Context getShellContext() {
        if (sShellContext != null) return sShellContext;
        try {
            if (Looper.getMainLooper() == null) {
                Looper.prepareMainLooper();
            }
            Class<?> atClass = Class.forName("android.app.ActivityThread");
            Object at = atClass.getMethod("systemMain").invoke(null);
            Context sysCtx = (Context) atClass.getMethod("getSystemContext").invoke(at);
            sShellContext = new FakeContext(sysCtx);
        } catch (Throwable ignored) {
        }
        return sShellContext;
    }

    public static void main(String[] args) {
        getShellContext();
        int maxSize = 1920;
        int bitRate = 12_000_000;
        int maxFps = 120;
        boolean enableAudio = true;
        String socketName = "scrcpy";

        for (String arg : args) {
            if (arg.startsWith("max_size=")) {
                maxSize = parseIntSafe(arg.substring(9), maxSize);
            } else if (arg.startsWith("video_bit_rate=") || arg.startsWith("bit_rate=")) {
                bitRate = parseIntSafe(arg.substring(arg.indexOf('=') + 1), bitRate);
            } else if (arg.startsWith("max_fps=")) {
                maxFps = parseIntSafe(arg.substring(8), maxFps);
            } else if (arg.startsWith("audio=")) {
                enableAudio = !"0".equals(arg.substring(6).trim());
            } else if (arg.startsWith("socket_name=")) {
                socketName = arg.substring(12);
            }
        }
        sMaxSize = maxSize;

        try (LocalServerSocket serverSocket = new LocalServerSocket(socketName)) {
            LocalSocket videoSocket = serverSocket.accept();
            final DataOutputStream videoOut = new DataOutputStream(videoSocket.getOutputStream());

            queryDisplayDimensions(maxSize);

            // 1. Dummy byte immediately upon video connection so client never deadlocks
            videoOut.writeByte(0);
            videoOut.flush();

            LocalSocket controlSocket = serverSocket.accept();
            final DataInputStream controlIn = new DataInputStream(controlSocket.getInputStream());

            // 2. 64-byte device name
            byte[] nameBytes = new byte[64];
            byte[] rawModel = (Build.MANUFACTURER + " " + Build.MODEL).getBytes(StandardCharsets.UTF_8);
            System.arraycopy(rawModel, 0, nameBytes, 0, Math.min(rawModel.length, 63));
            videoOut.write(nameBytes);
            // 3. 12-byte codec metadata ("h264", width, height)
            videoOut.writeBytes("h264");
            videoOut.writeInt(sVideoWidth);
            videoOut.writeInt(sVideoHeight);
            videoOut.flush();

            Thread controlThread = new Thread(() -> runControlLoop(controlIn), "scrcpy-control");
            controlThread.setDaemon(true);
            controlThread.start();

            if (enableAudio) {
                final String audioSockName = socketName + "_audio";
                Thread audioThread = new Thread(() -> streamAudioPcm(audioSockName), "scrcpy-audio");
                audioThread.setDaemon(true);
                audioThread.start();
            }

            streamDisplayH264(videoOut, bitRate, maxFps);
            System.exit(0);
        } catch (Throwable t) {
            t.printStackTrace(System.err);
            System.exit(1);
        }
    }

    private static int parseIntSafe(String s, int fallback) {
        try {
            return Integer.parseInt(s.trim());
        } catch (Exception e) {
            return fallback;
        }
    }

    private static void queryDisplayDimensions(int maxSize) {
        try {
            Class<?> dmgClass = Class.forName("android.hardware.display.DisplayManagerGlobal");
            Object dmg = dmgClass.getMethod("getInstance").invoke(null);
            Object displayInfo = dmgClass.getMethod("getDisplayInfo", int.class).invoke(dmg, 0);
            if (displayInfo != null) {
                int logicalW = displayInfo.getClass().getDeclaredField("logicalWidth").getInt(displayInfo);
                int logicalH = displayInfo.getClass().getDeclaredField("logicalHeight").getInt(displayInfo);
                if (logicalW > 0 && logicalH > 0) {
                    sDisplayWidth = logicalW;
                    sDisplayHeight = logicalH;
                }
            }
        } catch (Throwable ignored) {
        }

        int w = sDisplayWidth;
        int h = sDisplayHeight;
        if (maxSize > 0 && (w > maxSize || h > maxSize)) {
            if (w >= h) {
                h = (int) (((long) h * maxSize) / w);
                w = maxSize;
            } else {
                w = (int) (((long) w * maxSize) / h);
                h = maxSize;
            }
        }
        sVideoWidth = (w & ~7);
        sVideoHeight = (h & ~7);
        if (sVideoWidth < 128) sVideoWidth = 720;
        if (sVideoHeight < 128) sVideoHeight = 1280;
    }

    private static void streamAudioPcm(String audioSocketName) {
        AudioRecord recorder = null;
        try (LocalServerSocket audioServer = new LocalServerSocket(audioSocketName)) {
            LocalSocket audioSock = audioServer.accept();
            DataOutputStream audioOut = new DataOutputStream(audioSock.getOutputStream());

            int sampleRate = 48000;
            int minBuf = AudioRecord.getMinBufferSize(
                    sampleRate, AudioFormat.CHANNEL_IN_STEREO, AudioFormat.ENCODING_PCM_16BIT);
            int bufSize = Math.max(minBuf > 0 ? minBuf : 4096, 4096);

            Context shellCtx = getShellContext();
            AudioRecord.Builder builder = new AudioRecord.Builder()
                    .setAudioSource(MediaRecorder.AudioSource.REMOTE_SUBMIX)
                    .setAudioFormat(new AudioFormat.Builder()
                            .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                            .setSampleRate(sampleRate)
                            .setChannelMask(AudioFormat.CHANNEL_IN_STEREO)
                            .build())
                    .setBufferSizeInBytes(bufSize);
            if (Build.VERSION.SDK_INT >= 31 && shellCtx != null) {
                builder.setContext(shellCtx);
            }
            recorder = builder.build();

            if (recorder.getState() != AudioRecord.STATE_INITIALIZED) {
                return;
            }
            // Send 4-byte readiness magic so client knows audio socket is live
            audioOut.writeBytes("AUD0");
            audioOut.flush();

            recorder.startRecording();
            byte[] pcm = new byte[4096];
            while (RUNNING.get()) {
                int read = recorder.read(pcm, 0, pcm.length);
                if (read > 0) {
                    audioOut.write(pcm, 0, read);
                } else if (read < 0) {
                    break;
                }
            }
        } catch (Throwable t) {
            System.err.println("scrcpy-audio error: " + t);
        } finally {
            if (recorder != null) {
                try { recorder.stop(); } catch (Throwable ignored) {}
                try { recorder.release(); } catch (Throwable ignored) {}
            }
        }
    }

    private static IBinder createDisplaySurfaceBinder() throws Exception {
        boolean secure = Build.VERSION.SDK_INT < 30 || (Build.VERSION.SDK_INT == 30 && !"S".equals(Build.VERSION.CODENAME));
        try {
            Class<?> scClass = Class.forName("android.view.SurfaceControl");
            Method createMethod = scClass.getMethod("createDisplay", String.class, boolean.class);
            return (IBinder) createMethod.invoke(null, "msimirror", secure);
        } catch (NoSuchMethodException nsme) {
            // Android 14+ DisplayControl via ClassLoaderFactory
            Class<?> clf = Class.forName("com.android.internal.os.ClassLoaderFactory");
            Method createCl = clf.getDeclaredMethod(
                    "createClassLoader",
                    String.class, String.class, String.class, ClassLoader.class, int.class, boolean.class, String.class);
            createCl.setAccessible(true);
            ClassLoader cl = (ClassLoader) createCl.invoke(
                    null, "/system/framework/services.jar", null, null, ClassLoader.getSystemClassLoader(), 0, true, null);
            Class<?> dcClass = cl.loadClass("com.android.server.display.DisplayControl");
            Runtime.getRuntime().loadLibrary("android_servers");
            Method createMethod = dcClass.getMethod("createDisplay", String.class, boolean.class);
            return (IBinder) createMethod.invoke(null, "msimirror", false);
        }
    }

    private static void attachSurfaceToDisplay(IBinder displayToken, Surface surface) throws Exception {
        Class<?> scClass = Class.forName("android.view.SurfaceControl");
        scClass.getMethod("openTransaction").invoke(null);
        try {
            scClass.getMethod("setDisplaySurface", IBinder.class, Surface.class).invoke(null, displayToken, surface);
            scClass.getMethod("setDisplayProjection", IBinder.class, int.class, Rect.class, Rect.class)
                    .invoke(null, displayToken, 0,
                            new Rect(0, 0, sDisplayWidth, sDisplayHeight),
                            new Rect(0, 0, sVideoWidth, sVideoHeight));
            scClass.getMethod("setDisplayLayerStack", IBinder.class, int.class).invoke(null, displayToken, 0);
        } finally {
            scClass.getMethod("closeTransaction").invoke(null);
        }
    }

    private static Object createVirtualDisplayFallback(Surface surface) {
        try {
            Class<?> dmgClass = Class.forName("android.hardware.display.DisplayManagerGlobal");
            Object dmg = dmgClass.getMethod("getInstance").invoke(null);
            for (Method m : dmgClass.getMethods()) {
                if ("createVirtualDisplayWrapper".equals(m.getName()) || "createVirtualDisplay".equals(m.getName())) {
                    // Best-effort fallback on Android 14+ restricted builds
                    break;
                }
            }
        } catch (Throwable ignored) {
        }
        return null;
    }

    private static void destroyDisplaySurfaceBinder(IBinder displayToken) {
        if (displayToken == null) return;
        try {
            Class<?> scClass = Class.forName("android.view.SurfaceControl");
            scClass.getMethod("destroyDisplay", IBinder.class).invoke(null, displayToken);
            return;
        } catch (Throwable ignored) {}
        try {
            Class<?> clf = Class.forName("com.android.internal.os.ClassLoaderFactory");
            Method createCl = clf.getDeclaredMethod(
                    "createClassLoader",
                    String.class, String.class, String.class, ClassLoader.class, int.class, boolean.class, String.class);
            createCl.setAccessible(true);
            ClassLoader cl = (ClassLoader) createCl.invoke(
                    null, "/system/framework/services.jar", null, null, ClassLoader.getSystemClassLoader(), 0, true, null);
            Class<?> dcClass = cl.loadClass("com.android.server.display.DisplayControl");
            dcClass.getMethod("destroyDisplay", IBinder.class).invoke(null, displayToken);
        } catch (Throwable ignored) {}
    }

    private static void registerDisplayChangeListener() {
        try {
            Context ctx = getShellContext();
            if (ctx == null) return;
            android.os.Handler handler = new android.os.Handler(Looper.getMainLooper());
            if (Build.VERSION.SDK_INT >= 34) {
                try {
                    Class<?> wmClass = Class.forName("android.view.WindowManagerGlobal");
                    Object wms = wmClass.getMethod("getWindowManagerService").invoke(null);
                    Class<?> listenerClass = Class.forName("android.view.IDisplayWindowListener");
                    Object proxy = java.lang.reflect.Proxy.newProxyInstance(
                            listenerClass.getClassLoader(),
                            new Class<?>[]{listenerClass},
                            (p, method, args) -> {
                                String name = method.getName();
                                if ("onDisplayConfigurationChanged".equals(name) || "onDisplayAdded".equals(name)) {
                                    VIDEO_RESET_REQUESTED.set(true);
                                }
                                return null;
                            });
                    wms.getClass().getMethod("registerDisplayWindowListener", listenerClass).invoke(wms, proxy);
                    return;
                } catch (Throwable ignored) {}
            }
            android.hardware.display.DisplayManager dm =
                    (android.hardware.display.DisplayManager) ctx.getSystemService(Context.DISPLAY_SERVICE);
            if (dm != null) {
                dm.registerDisplayListener(new android.hardware.display.DisplayManager.DisplayListener() {
                    @Override public void onDisplayAdded(int displayId) {}
                    @Override public void onDisplayRemoved(int displayId) {}
                    @Override public void onDisplayChanged(int displayId) {
                        if (displayId == 0) {
                            VIDEO_RESET_REQUESTED.set(true);
                        }
                    }
                }, handler);
            }
        } catch (Throwable ignored) {}
    }

    private static void streamDisplayH264(DataOutputStream out, int bitRate, int maxFps) throws Exception {
        registerDisplayChangeListener();
        final int[] fallbackSizes = {0, 1920, 1600, 1280, 1024, 800};

        while (RUNNING.get()) {
            VIDEO_RESET_REQUESTED.set(false);
            queryDisplayDimensions(sMaxSize);

            MediaCodec codec = null;
            Surface inputSurface = null;
            IBinder displayBinder = null;

            int baseMaxSize = sMaxSize;
            for (int fb : fallbackSizes) {
                if (fb > 0 && baseMaxSize > 0 && fb >= baseMaxSize) continue;
                int tryMaxSize = (fb == 0) ? baseMaxSize : fb;
                queryDisplayDimensions(tryMaxSize);
                try {
                    MediaFormat format = MediaFormat.createVideoFormat(MediaFormat.MIMETYPE_VIDEO_AVC, sVideoWidth, sVideoHeight);
                    format.setInteger(MediaFormat.KEY_COLOR_FORMAT, MediaCodecInfo.CodecCapabilities.COLOR_FormatSurface);
                    format.setInteger(MediaFormat.KEY_BIT_RATE, bitRate);
                    format.setInteger(MediaFormat.KEY_FRAME_RATE, maxFps > 0 ? maxFps : 60);
                    format.setInteger(MediaFormat.KEY_I_FRAME_INTERVAL, 1);
                    format.setLong(MediaFormat.KEY_REPEAT_PREVIOUS_FRAME_AFTER, 100_000L);
                    if (Build.VERSION.SDK_INT >= 29 && maxFps > 0) {
                        format.setFloat("max-fps-to-encoder", (float) maxFps);
                    }
                    if (Build.VERSION.SDK_INT >= 30) {
                        format.setInteger("low-latency", 1);
                    }

                    codec = MediaCodec.createEncoderByType(MediaFormat.MIMETYPE_VIDEO_AVC);
                    codec.configure(format, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE);
                    inputSurface = codec.createInputSurface();
                    codec.start();
                    break;
                } catch (Throwable t) {
                    System.err.println("scrcpy-encoder init failed at " + sVideoWidth + "x" + sVideoHeight + ": " + t);
                    if (codec != null) {
                        try { codec.release(); } catch (Throwable ignored) {}
                        codec = null;
                    }
                    if (inputSurface != null) {
                        try { inputSurface.release(); } catch (Throwable ignored) {}
                        inputSurface = null;
                    }
                }
            }

            if (codec == null || inputSurface == null) {
                throw new IllegalStateException("Failed to initialize any H.264 encoder");
            }

            try {
                displayBinder = createDisplaySurfaceBinder();
                attachSurfaceToDisplay(displayBinder, inputSurface);
            } catch (Throwable t) {
                createVirtualDisplayFallback(inputSurface);
            }

            sActiveCodec = codec;
            MediaCodec.BufferInfo bufferInfo = new MediaCodec.BufferInfo();
            byte[] transferBuf = new byte[256 * 1024];

            try {
                long lastDisplayCheck = 0;
                while (RUNNING.get() && !VIDEO_RESET_REQUESTED.get()) {
                    long nowMs = SystemClock.uptimeMillis();
                    if (nowMs - lastDisplayCheck > 300) {
                        lastDisplayCheck = nowMs;
                        int prevW = sDisplayWidth;
                        int prevH = sDisplayHeight;
                        queryDisplayDimensions(sMaxSize);
                        if (sDisplayWidth != prevW || sDisplayHeight != prevH) {
                            // Orientation or geometry changed: restart encoder in-place without dropping control socket
                            VIDEO_RESET_REQUESTED.set(true);
                            break;
                        }
                    }
                    int outIndex = codec.dequeueOutputBuffer(bufferInfo, 50_000L);
                    if (outIndex >= 0) {
                        ByteBuffer encoded = codec.getOutputBuffer(outIndex);
                        if (encoded != null && bufferInfo.size > 0) {
                            encoded.position(bufferInfo.offset);
                            encoded.limit(bufferInfo.offset + bufferInfo.size);

                            long ptsAndFlags = bufferInfo.presentationTimeUs & 0x3FFFFFFFFFFFFFFFL;
                            if ((bufferInfo.flags & MediaCodec.BUFFER_FLAG_CODEC_CONFIG) != 0) {
                                ptsAndFlags |= PACKET_FLAG_CONFIG;
                            } else if ((bufferInfo.flags & MediaCodec.BUFFER_FLAG_KEY_FRAME) != 0) {
                                ptsAndFlags |= PACKET_FLAG_KEY_FRAME;
                            }

                            if (transferBuf.length < bufferInfo.size) {
                                transferBuf = new byte[bufferInfo.size];
                            }
                            encoded.get(transferBuf, 0, bufferInfo.size);

                            out.writeLong(ptsAndFlags);
                            out.writeInt(bufferInfo.size);
                            out.write(transferBuf, 0, bufferInfo.size);
                            out.flush();
                        }
                        codec.releaseOutputBuffer(outIndex, false);
                    }
                }
            } finally {
                sActiveCodec = null;
                try { codec.stop(); } catch (Throwable ignored) {}
                try { codec.release(); } catch (Throwable ignored) {}
                try { inputSurface.release(); } catch (Throwable ignored) {}
                destroyDisplaySurfaceBinder(displayBinder);
            }
        }
        System.exit(0);
    }

    // Multi-touch state tracker for up to 16 simultaneous gaming touch pointers
    private static final class PointerSlot {
        boolean active;
        long pointerId;
        float x;
        float y;
        float pressure;
    }

    private static final PointerSlot[] SLOTS = new PointerSlot[MAX_POINTERS];
    private static long sDownTime = 0L;
    private static long sLastEventTime = 0L;

    static {
        for (int i = 0; i < MAX_POINTERS; ++i) {
            SLOTS[i] = new PointerSlot();
        }
    }

    private static Object sInputManager;
    private static Method sInjectInputEvent;

    private static void injectEvent(InputEvent event) {
        try {
            if (sInputManager == null) {
                Class<?> imClass = Class.forName("android.hardware.input.InputManager");
                sInputManager = imClass.getMethod("getInstance").invoke(null);
                sInjectInputEvent = imClass.getMethod("injectInputEvent", InputEvent.class, int.class);
            }
            sInjectInputEvent.invoke(sInputManager, event, 0 /* INJECT_INPUT_EVENT_MODE_ASYNC */);
        } catch (Throwable ignored) {
        }
    }

    private static void injectKey(int action, int keyCode, int repeat, int metaState) {
        long now = SystemClock.uptimeMillis();
        KeyEvent ev = new KeyEvent(now, now, action, keyCode, repeat, metaState,
                KeyCharacterMap.VIRTUAL_KEYBOARD, 0, 0, InputDevice.SOURCE_KEYBOARD);
        injectEvent(ev);
    }

    private static synchronized void injectTouch(int action, long pointerId, int x, int y, int screenW, int screenH, float pressure) {
        float mappedX = screenW > 0 ? ((float) x * sDisplayWidth) / screenW : x;
        float mappedY = screenH > 0 ? ((float) y * sDisplayHeight) / screenH : y;

        int slotIndex = -1;
        boolean newlyDown = false;
        for (int i = 0; i < MAX_POINTERS; ++i) {
            if (SLOTS[i].active && SLOTS[i].pointerId == pointerId) {
                slotIndex = i;
                break;
            }
        }
        if (slotIndex < 0) {
            if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) return;
            for (int i = 0; i < MAX_POINTERS; ++i) {
                if (!SLOTS[i].active) {
                    slotIndex = i;
                    SLOTS[i].active = true;
                    SLOTS[i].pointerId = pointerId;
                    newlyDown = true;
                    break;
                }
            }
        }
        if (slotIndex < 0) return;

        // If pointer is already down and another ACTION_DOWN arrives, treat as MOVE so multi-touch stays valid
        int effectiveAction = action;
        if (effectiveAction == MotionEvent.ACTION_DOWN && !newlyDown) {
            effectiveAction = MotionEvent.ACTION_MOVE;
        }

        SLOTS[slotIndex].x = mappedX;
        SLOTS[slotIndex].y = mappedY;
        SLOTS[slotIndex].pressure = pressure;

        int pointerCount = 0;
        int actionPointerIndex = 0;
        MotionEvent.PointerProperties[] props = new MotionEvent.PointerProperties[MAX_POINTERS];
        MotionEvent.PointerCoords[] coords = new MotionEvent.PointerCoords[MAX_POINTERS];

        for (int i = 0; i < MAX_POINTERS; ++i) {
            if (SLOTS[i].active) {
                if (i == slotIndex) {
                    actionPointerIndex = pointerCount;
                }
                MotionEvent.PointerProperties p = new MotionEvent.PointerProperties();
                p.id = i;
                p.toolType = MotionEvent.TOOL_TYPE_FINGER;
                props[pointerCount] = p;

                MotionEvent.PointerCoords c = new MotionEvent.PointerCoords();
                c.x = SLOTS[i].x;
                c.y = SLOTS[i].y;
                c.pressure = SLOTS[i].pressure;
                c.size = 0.05f;
                coords[pointerCount] = c;
                pointerCount++;
            }
        }

        long rawNow = SystemClock.uptimeMillis();
        long eventTime = Math.max(rawNow, sLastEventTime);
        if (effectiveAction != MotionEvent.ACTION_MOVE && eventTime == sLastEventTime) {
            eventTime = sLastEventTime + 1;
        }
        sLastEventTime = eventTime;

        int finalAction = effectiveAction;
        boolean resetDownTime = false;
        if (effectiveAction == MotionEvent.ACTION_DOWN) {
            if (pointerCount == 1) {
                sDownTime = eventTime;
                finalAction = MotionEvent.ACTION_DOWN;
            } else {
                if (sDownTime <= 0 || sDownTime > eventTime) {
                    sDownTime = eventTime;
                }
                finalAction = MotionEvent.ACTION_POINTER_DOWN | (actionPointerIndex << MotionEvent.ACTION_POINTER_INDEX_SHIFT);
            }
        } else if (effectiveAction == MotionEvent.ACTION_UP || effectiveAction == MotionEvent.ACTION_CANCEL) {
            if (pointerCount == 1) {
                finalAction = (effectiveAction == MotionEvent.ACTION_CANCEL) ? MotionEvent.ACTION_CANCEL : MotionEvent.ACTION_UP;
                resetDownTime = true;
            } else {
                finalAction = MotionEvent.ACTION_POINTER_UP | (actionPointerIndex << MotionEvent.ACTION_POINTER_INDEX_SHIFT);
            }
            SLOTS[slotIndex].active = false;
        } else {
            finalAction = MotionEvent.ACTION_MOVE;
        }

        MotionEvent ev = MotionEvent.obtain(
                sDownTime > 0 ? sDownTime : eventTime,
                eventTime,
                finalAction,
                pointerCount,
                props,
                coords,
                0,
                0,
                1.0f,
                1.0f,
                0,
                0,
                InputDevice.SOURCE_TOUCHSCREEN,
                0);
        injectEvent(ev);
        ev.recycle();
        if (resetDownTime) {
            sDownTime = 0L;
        }
    }

    private static void injectScroll(int x, int y, int screenW, int screenH, float hScroll, float vScroll) {
        float mappedX = screenW > 0 ? ((float) x * sDisplayWidth) / screenW : x;
        float mappedY = screenH > 0 ? ((float) y * sDisplayHeight) / screenH : y;
        long now = SystemClock.uptimeMillis();

        MotionEvent.PointerProperties[] props = new MotionEvent.PointerProperties[1];
        props[0] = new MotionEvent.PointerProperties();
        props[0].id = 0;
        props[0].toolType = MotionEvent.TOOL_TYPE_MOUSE;

        MotionEvent.PointerCoords[] coords = new MotionEvent.PointerCoords[1];
        coords[0] = new MotionEvent.PointerCoords();
        coords[0].x = mappedX;
        coords[0].y = mappedY;
        coords[0].setAxisValue(MotionEvent.AXIS_HSCROLL, hScroll);
        coords[0].setAxisValue(MotionEvent.AXIS_VSCROLL, vScroll);

        MotionEvent ev = MotionEvent.obtain(now, now, MotionEvent.ACTION_SCROLL, 1, props, coords,
                0, 0, 1.0f, 1.0f, 0, 0, InputDevice.SOURCE_MOUSE, 0);
        injectEvent(ev);
        ev.recycle();
    }

    private static void setScreenPowerMode(int mode) {
        try {
            if (sBuiltInDisplayToken == null) {
                Class<?> scClass = Class.forName("android.view.SurfaceControl");
                try {
                    sBuiltInDisplayToken = (IBinder) scClass.getMethod("getInternalDisplayToken").invoke(null);
                } catch (NoSuchMethodException e) {
                    sBuiltInDisplayToken = (IBinder) scClass.getMethod("getBuiltInDisplay", int.class).invoke(null, 0);
                }
            }
            if (sBuiltInDisplayToken != null) {
                Class<?> scClass = Class.forName("android.view.SurfaceControl");
                scClass.getMethod("setDisplayPowerMode", IBinder.class, int.class).invoke(null, sBuiltInDisplayToken, mode);
            }
        } catch (Throwable ignored) {
        }
    }

    private static void rotateDevice() {
        try {
            Class<?> smClass = Class.forName("android.os.ServiceManager");
            IBinder wmBinder = (IBinder) smClass.getMethod("getService", String.class).invoke(null, "window");
            Class<?> wmStub = Class.forName("android.view.IWindowManager$Stub");
            Object wm = wmStub.getMethod("asInterface", IBinder.class).invoke(null, wmBinder);
            int cur = 0;
            try {
                cur = (Integer) wm.getClass().getMethod("getDefaultDisplayRotation").invoke(wm);
            } catch (NoSuchMethodException e) {
                cur = (Integer) wm.getClass().getMethod("getRotation").invoke(wm);
            }
            int next = (cur + 1) & 3;
            try {
                wm.getClass().getMethod("freezeRotation", int.class, String.class).invoke(wm, next, "msimirror");
            } catch (NoSuchMethodException e) {
                wm.getClass().getMethod("freezeRotation", int.class).invoke(wm, next);
            }
        } catch (Throwable ignored) {
        }
    }

    private static void runControlLoop(DataInputStream in) {
        try {
            while (RUNNING.get()) {
                int type = in.readUnsignedByte();
                switch (type) {
                    case MSG_INJECT_KEYCODE: {
                        int action = in.readUnsignedByte();
                        int keycode = in.readInt();
                        int repeat = in.readInt();
                        int meta = in.readInt();
                        injectKey(action, keycode, repeat, meta);
                        break;
                    }
                    case MSG_INJECT_TEXT: {
                        int len = in.readInt();
                        if (len > 0 && len < 65536) {
                            byte[] utf8 = new byte[len];
                            in.readFully(utf8);
                            String text = new String(utf8, StandardCharsets.UTF_8);
                            KeyCharacterMap kcm = KeyCharacterMap.load(KeyCharacterMap.VIRTUAL_KEYBOARD);
                            KeyEvent[] events = kcm.getEvents(text.toCharArray());
                            if (events != null) {
                                for (KeyEvent ev : events) injectEvent(ev);
                            }
                        }
                        break;
                    }
                    case MSG_INJECT_TOUCH_EVENT: {
                        int action = in.readUnsignedByte();
                        long pointerId = in.readLong();
                        int x = in.readInt();
                        int y = in.readInt();
                        int screenW = in.readUnsignedShort();
                        int screenH = in.readUnsignedShort();
                        int pressureU16 = in.readUnsignedShort();
                        in.readInt(); // actionButton
                        in.readInt(); // buttons
                        float pressure = pressureU16 / 65535.0f;
                        injectTouch(action, pointerId, x, y, screenW, screenH, pressure);
                        break;
                    }
                    case MSG_INJECT_SCROLL_EVENT: {
                        int x = in.readInt();
                        int y = in.readInt();
                        int screenW = in.readUnsignedShort();
                        int screenH = in.readUnsignedShort();
                        float hScroll = in.readShort() / 2048.0f;
                        float vScroll = in.readShort() / 2048.0f;
                        in.readInt(); // buttons
                        injectScroll(x, y, screenW, screenH, hScroll, vScroll);
                        break;
                    }
                    case MSG_BACK_OR_SCREEN_ON: {
                        int action = in.readUnsignedByte();
                        injectKey(action, KeyEvent.KEYCODE_BACK, 0, 0);
                        break;
                    }
                    case MSG_SET_DISPLAY_POWER: {
                        boolean on = in.readUnsignedByte() != 0;
                        setScreenPowerMode(on ? 2 : 0);
                        break;
                    }
                    case MSG_ROTATE_DEVICE: {
                        rotateDevice();
                        break;
                    }
                    case MSG_REQUEST_KEYFRAME: {
                        try {
                            MediaCodec c = sActiveCodec;
                            if (c != null) {
                                Bundle p = new Bundle();
                                p.putInt(MediaCodec.PARAMETER_KEY_REQUEST_SYNC_FRAME, 0);
                                c.setParameters(p);
                            }
                        } catch (Throwable ignored) {}
                        break;
                    }
                    case MSG_RESET_VIDEO: {
                        VIDEO_RESET_REQUESTED.set(true);
                        break;
                    }
                    default:
                        break;
                }
            }
        } catch (EOFException eof) {
            RUNNING.set(false);
            System.exit(0);
        } catch (IOException ioe) {
            RUNNING.set(false);
            System.exit(0);
        }
    }
}
