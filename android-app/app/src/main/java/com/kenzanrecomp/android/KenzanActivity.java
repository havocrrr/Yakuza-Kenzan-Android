package com.kenzanrecomp.android;

import android.content.pm.ActivityInfo;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.system.Os;
import android.util.Log;
import android.view.View;
import android.view.WindowManager;
import android.widget.RelativeLayout;

import org.libsdl.app.SDLActivity;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;

public class KenzanActivity extends SDLActivity {
    private static final String TAG = "KenzanRecomp";
    private volatile boolean logSyncRunning = false;
    private TouchOverlayView touchOverlay;

    public static native void nativeSetTouchPadState(
            int buttons, int lx, int ly, int rx, int ry, int l2, int r2);

    public static native void nativeToggleOverlayMenu();

    public static native boolean nativeIsOverlayMenuOpen();

    public static native void nativeOnTrimMemory(int level);

    @Override
    protected String[] getLibraries() {
        return new String[] {
                "c++_shared",
                "SDL2",
                "main"
        };
    }

    @Override
    public void setOrientationBis(int w, int h, boolean resizable, String hint) {
        setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE);
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE);
        setupEnvironmentBeforeNative();
        super.onCreate(savedInstanceState);
        setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE);

        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        if (Build.VERSION.SDK_INT >= 28) {
            WindowManager.LayoutParams lp = getWindow().getAttributes();
            lp.layoutInDisplayCutoutMode =
                    WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
            getWindow().setAttributes(lp);
        }
        hideSystemUi();

        if (mLayout != null) {
            touchOverlay = new TouchOverlayView(this);
            RelativeLayout.LayoutParams params = new RelativeLayout.LayoutParams(
                    RelativeLayout.LayoutParams.MATCH_PARENT,
                    RelativeLayout.LayoutParams.MATCH_PARENT);
            mLayout.addView(touchOverlay, params);
        }

        startPeriodicDriveLogSync();
    }

    private void startPeriodicDriveLogSync() {
        logSyncRunning = true;
        Thread syncThread = new Thread(() -> {
            while (logSyncRunning) {
                try {
                    Thread.sleep(15000);
                } catch (InterruptedException e) {
                    break;
                }
                if (!logSyncRunning) break;
                DriveLogSync.syncIfNeededAsync(getApplicationContext(), false, null);
            }
        }, "KenzanLogSyncTimer");
        syncThread.setDaemon(true);
        syncThread.start();
    }

    @Override
    protected void onResume() {
        super.onResume();
        setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE);
        hideSystemUi();
        if (touchOverlay != null) {
            touchOverlay.reloadPreferences();
        }
    }

    @Override
    protected void onPause() {
        DriveLogSync.syncIfNeededAsync(getApplicationContext(), true, null);
        super.onPause();
    }

    @Override
    protected void onDestroy() {
        logSyncRunning = false;
        DriveLogSync.syncIfNeededAsync(getApplicationContext(), true, null);
        super.onDestroy();
    }

    @Override
    public void onTrimMemory(int level) {
        super.onTrimMemory(level);
        if (level >= TRIM_MEMORY_RUNNING_LOW) {
            Log.w(TAG, "onTrimMemory level=" + level);
            try {
                nativeOnTrimMemory(level);
            } catch (UnsatisfiedLinkError ignored) {}
        }
    }

    @Override
    public void onLowMemory() {
        super.onLowMemory();
        Log.w(TAG, "onLowMemory");
        try {
            nativeOnTrimMemory(TRIM_MEMORY_RUNNING_CRITICAL);
        } catch (UnsatisfiedLinkError ignored) {}
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) hideSystemUi();
    }

    private void hideSystemUi() {
        View decor = getWindow().getDecorView();
        decor.setSystemUiVisibility(
                View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                        | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                        | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                        | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                        | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                        | View.SYSTEM_UI_FLAG_FULLSCREEN);
    }

    private void deleteRecursive(File f) {
        if (f == null || !f.exists()) return;
        if (f.isDirectory()) {
            File[] children = f.listFiles();
            if (children != null) {
                for (File c : children) deleteRecursive(c);
            }
        }
        //noinspection ResultOfMethodCallIgnored
        f.delete();
    }

    private void setupEnvironmentBeforeNative() {
        File baseExt = getExternalFilesDir(null);
        if (baseExt == null) baseExt = getFilesDir();

        File activeRoot = OverlayConfig.getActiveStorageRoot(this);
        File gamedata = new File(activeRoot, "gamedata");
        File hdd0 = new File(gamedata, "dev_hdd0");
        File savedata = new File(hdd0, "home/00000001/savedata");
        File hdd0Game = new File(hdd0, "game");
        File trophies = new File(gamedata, "trophies");
        File mods = new File(activeRoot, "mods");
        File hdd1 = new File(baseExt, "hdd1");
        File flash = new File(baseExt, "dev_flash");
        File cache = new File(activeRoot, "shader_cache");
        File logs = new File(baseExt, "logs");
        File gameDefault = new File(baseExt, "game");
        for (File d : new File[]{gamedata, hdd0, savedata, hdd0Game, trophies, mods, hdd1, flash, cache, logs, gameDefault}) {
            if (!d.exists()) {
                //noinspection ResultOfMethodCallIgnored
                d.mkdirs();
            }
        }
        deleteRecursive(new File(hdd1, "cache"));

        String vfsRoot = getIntent().getStringExtra("vfs_root");
        if (vfsRoot == null || vfsRoot.isEmpty()) {
            if (new File(gameDefault, "PS3_GAME/USRDIR").isDirectory()) {
                vfsRoot = gameDefault.getAbsolutePath();
            } else if ((Build.VERSION.SDK_INT < 30 || Environment.isExternalStorageManager())
                    && new File("/sdcard/Kenzan/PS3_GAME/USRDIR").isDirectory()) {
                vfsRoot = "/sdcard/Kenzan";
            } else {
                vfsRoot = gameDefault.getAbsolutePath();
            }
        }

        File ebootOut = new File(getFilesDir(), "EBOOT.elf");
        extractAssetIfNeeded("EBOOT.elf", ebootOut);

        // Point PS3_OVERLAY_INI directly to the persistent overlay.ini BEFORE libmain.so loads,
        // so vk_overlay's static preload() reads the user's saved settings immediately.
        File overlayIni = OverlayConfig.getOverlayIniFile(this);

        String modPath = getApplicationInfo().nativeLibraryDir + "/libInfamous2Game.so";
        setEnv("SDL_ORIENTATIONS", "LandscapeLeft LandscapeRight");
        setEnv("PS3_VERBOSE", "0");
        setEnv("KZ_FLIPMARK", "1");
        setEnv("KZ_ANDROID_WORK_DIR", activeRoot.getAbsolutePath());
        setEnv("PS3_GAMEDATA_ROOT", gamedata.getAbsolutePath());
        setEnv("PS3_VFS_ROOT", vfsRoot);
        setEnv("PS3_HDD0_ROOT", hdd0.getAbsolutePath());
        setEnv("PS3_HDD1_ROOT", hdd1.getAbsolutePath());
        setEnv("PS3_DEV_FLASH", flash.getAbsolutePath());
        setEnv("PS3RECOMP_SPIRV_CACHE", cache.getAbsolutePath());
        setEnv("PS3RECOMP_VK_WINDOW", "1");
        setEnv("PS3RECOMP_VK_SHADER_CACHE", cache.getAbsolutePath());
        setEnv("PS3_OVERLAY_INI", overlayIni.getAbsolutePath());
        // Pass user-configurable defaults via PS3_OVERLAY_DEFAULTS (never hardcoded setEnv),
        // so any setting saved in overlay.ini always takes precedence across restarts!
        setEnv("PS3_OVERLAY_DEFAULTS",
                "KZ_FPS=30;PS3RECOMP_VK_PRESENT=fifo;PS3RECOMP_AA=off;" +
                "PS3RECOMP_UPSCALE=bilinear;PS3RECOMP_SHARPEN=0;PS3RECOMP_ANISO=4;" +
                "PS3RECOMP_RENDER_SCALE=1");
        setEnv("PS3RECOMP_WTRACK", "1");
        setEnv("PS3RECOMP_VK_FIF", "2");
        setEnv("PS3RECOMP_VK_STAGE_MB", "16");
        setEnv("PS3RECOMP_VK_TEXSUB_MB", "160");
        setEnv("PS3RECOMP_ENG_TEXCACHE_MB", "160");
        setEnv("PS3RECOMP_ENG_TEXCACHE", "2048");
        setEnv("PS3RECOMP_VRAM_PRESSURE", "1");
        setEnv("PS3RECOMP_VRAM_BUDGET_MB", "640");
        setEnv("PS3RECOMP_VRAM_LOG", "15");
        setEnv("PS3RECOMP_VK_DEAD_IMG", "128");
        setEnv("PS3RECOMP_VK_PIPE_COLD_SYNC", "0");
        setEnv("PS3RECOMP_VK_PIPE_ASYNC", "1");
        setEnv("PS3RECOMP_VK_PIPE_HOLD_MS", "0");
        setEnv("PS3RECOMP_VK_PIPE_THREADS", "2");
        setEnv("PS3RECOMP_VP_PRECISE", "0");
        setEnv("PS3RECOMP_VK_PIPE_PREWARM", "0");
        setEnv("PS3RECOMP_VK_PIPE_RECIPES", "0");
        setEnv("KZ_INI", new File(activeRoot, "kenzan.ini").getAbsolutePath());
        setEnv("PS3_INPUT_MAP", new File(activeRoot, "input.toml").getAbsolutePath());
        setEnv("PS3_LOOSE_MODS_DIR", mods.getAbsolutePath());
        setEnv("PS3_GAME_MODULE", modPath);
        setEnv("KZ_ANDROID_EBOOT", ebootOut.getAbsolutePath());
        setEnv("KZ_ANDROID_LOG_DIR", logs.getAbsolutePath());
        setEnv("PS3_TITLE", "Ryu ga Gotoku Kenzan! (Android)");

        Log.i(TAG, "Env configured: vfs=" + vfsRoot + " gamedata=" + gamedata.getAbsolutePath()
                + " overlay_ini=" + overlayIni.getAbsolutePath()
                + " mod=" + modPath + " eboot=" + ebootOut.getAbsolutePath());
    }

    private void setEnv(String key, String value) {
        try {
            Os.setenv(key, value, true);
        } catch (Exception e) {
            Log.e(TAG, "setenv failed for " + key, e);
        }
    }

    private void extractAssetIfNeeded(String assetName, File dest) {
        try {
            long expectedSize = -1;
            try (InputStream probe = getAssets().open(assetName)) {
                byte[] skipBuf = new byte[65536];
                long total = 0;
                int r;
                while ((r = probe.read(skipBuf)) > 0) total += r;
                expectedSize = total;
            }
            if (dest.isFile() && expectedSize > 0 && dest.length() == expectedSize) {
                return;
            }
            try (InputStream in = getAssets().open(assetName);
                 FileOutputStream out = new FileOutputStream(dest)) {
                byte[] buf = new byte[65536];
                int r;
                while ((r = in.read(buf)) > 0) out.write(buf, 0, r);
            }
            Log.i(TAG, "Extracted " + assetName + " (" + dest.length() + " bytes)");
        } catch (Exception e) {
            Log.e(TAG, "Failed extracting asset " + assetName, e);
        }
    }
}
