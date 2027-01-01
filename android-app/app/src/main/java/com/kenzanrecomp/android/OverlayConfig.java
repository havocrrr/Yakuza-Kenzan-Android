package com.kenzanrecomp.android;

import android.content.Context;
import android.content.SharedPreferences;
import android.os.Build;
import android.os.Environment;
import android.util.Log;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStreamReader;
import java.io.OutputStreamWriter;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;

/**
 * Shared persistence helper for overlay.ini (synced between SetupActivity and native vk_overlay)
 * and touch-controller preferences in SharedPreferences.
 */
public final class OverlayConfig {
    private static final String TAG = "KenzanConfig";
    public static final String TOUCH_PREFS = "kenzan_touch_prefs";
    public static final String PERSIST_ROOT = "/sdcard/Kenzan";

    // Touch preference keys
    public static final String KEY_TOUCH_ENABLED = "touch_enabled";
    public static final String KEY_FLOATING_STICKS = "touch_floating_sticks";
    public static final String KEY_HAPTICS = "touch_haptics";
    public static final String KEY_SHOW_L3R3 = "touch_show_l3r3";
    public static final String KEY_OPACITY = "touch_opacity";
    public static final String KEY_SCALE = "touch_scale";

    private OverlayConfig() {}

    public static boolean hasAllFilesAccess() {
        return Build.VERSION.SDK_INT < 30 || Environment.isExternalStorageManager();
    }

    public static File getBaseExtDir(Context ctx) {
        File ext = ctx.getExternalFilesDir(null);
        return ext != null ? ext : ctx.getFilesDir();
    }

    /**
     * Returns /sdcard/Kenzan if All-Files Access is granted and the directory can be used,
     * otherwise falls back to app-private external files directory.
     * Matches port/main.cpp persistent storage selection so SetupActivity, KenzanActivity,
     * and native vk_overlay always read/write the exact same overlay.ini file.
     */
    public static File getActiveStorageRoot(Context ctx) {
        if (hasAllFilesAccess()) {
            File persist = new File(PERSIST_ROOT);
            if (!persist.exists()) {
                //noinspection ResultOfMethodCallIgnored
                persist.mkdirs();
            }
            if (persist.isDirectory() && persist.canWrite()) {
                return persist;
            }
        }
        File base = getBaseExtDir(ctx);
        if (!base.exists()) {
            //noinspection ResultOfMethodCallIgnored
            base.mkdirs();
        }
        return base;
    }

    public static File getOverlayIniFile(Context ctx) {
        return new File(getActiveStorageRoot(ctx), "overlay.ini");
    }

    public static File getShaderCacheDir(Context ctx) {
        return new File(getActiveStorageRoot(ctx), "shader_cache");
    }

    public static File getSaveDataDir(Context ctx) {
        return new File(getActiveStorageRoot(ctx), "gamedata/dev_hdd0/home/00000001/savedata");
    }

    /**
     * S23 recommended defaults (matching v43p verified 30 FPS Balanced profile).
     */
    public static LinkedHashMap<String, String> getRecommendedDefaults() {
        LinkedHashMap<String, String> d = new LinkedHashMap<>();
        d.put("KZ_FPS", "30");
        d.put("KZ_TURNIP", "1");
        d.put("PS3RECOMP_VK_PRESENT", "fifo");
        d.put("PS3RECOMP_RENDER_SCALE", "1");
        d.put("PS3RECOMP_ANISO", "4");
        d.put("PS3RECOMP_AA", "off");
        d.put("PS3RECOMP_UPSCALE", "bilinear");
        d.put("PS3RECOMP_SHARPEN", "0");
        d.put("PS3RECOMP_ASPECT", "16:9");
        d.put("KZ_PROP_DIST", "100");
        d.put("KZ_SIZE_CULL", "2");
        d.put("KZ_CROWD_CAP", "6");
        d.put("KZ_SHADOW_RANGE", "32");
        d.put("PS3_OVERLAY_HUD", "0");
        d.put("PS3_OVERLAY_HUD_CORNER", "1");
        d.put("PS3_OVERLAY_HUD_GRAPH", "0");
        d.put("PS3_OVERLAY_HUD_CPU", "0");
        d.put("PS3_OVERLAY_THEME", "hero");
        return d;
    }

    /**
     * Loads key=value pairs from overlay.ini. Missing keys are NOT filled in automatically;
     * callers use getWithDefault() so existing untouched keys are preserved.
     */
    public static LinkedHashMap<String, String> loadIni(File file) {
        LinkedHashMap<String, String> map = new LinkedHashMap<>();
        if (file == null || !file.isFile()) return map;
        try (BufferedReader br = new BufferedReader(
                new InputStreamReader(new FileInputStream(file), StandardCharsets.UTF_8))) {
            String line;
            while ((line = br.readLine()) != null) {
                String s = line.trim();
                if (s.isEmpty() || s.startsWith("#") || s.startsWith(";") || s.startsWith("[")) {
                    continue;
                }
                int eq = s.indexOf('=');
                if (eq <= 0) continue;
                String k = s.substring(0, eq).trim();
                String v = s.substring(eq + 1).trim();
                if (!k.isEmpty()) {
                    map.put(k, v);
                }
            }
        } catch (Exception e) {
            Log.w(TAG, "Failed reading " + file.getAbsolutePath() + ": " + e.getMessage());
        }
        return map;
    }

    /**
     * Merges updated key/values into overlay.ini while preserving any extra/unknown keys
     * written by the native overlay, using atomic temp-file + rename when possible.
     */
    public static boolean saveIni(File file, Map<String, String> updates) {
        if (file == null) return false;
        File parent = file.getParentFile();
        if (parent != null && !parent.exists()) {
            //noinspection ResultOfMethodCallIgnored
            parent.mkdirs();
        }
        LinkedHashMap<String, String> merged = loadIni(file);
        for (Map.Entry<String, String> e : updates.entrySet()) {
            if (e.getKey() != null && e.getValue() != null) {
                merged.put(e.getKey(), e.getValue());
            }
        }

        File tmp = new File(file.getParentFile(), file.getName() + ".tmp");
        try (OutputStreamWriter w = new OutputStreamWriter(
                new FileOutputStream(tmp), StandardCharsets.UTF_8)) {
            w.write("# Yakuza Kenzan! Android overlay settings (auto-synced with in-game menu)\n");
            for (Map.Entry<String, String> e : merged.entrySet()) {
                w.write(e.getKey());
                w.write('=');
                w.write(e.getValue());
                w.write('\n');
            }
            w.flush();
        } catch (Exception e) {
            Log.e(TAG, "Failed writing temp ini: " + e.getMessage());
            return false;
        }
        if (tmp.renameTo(file)) {
            return true;
        }
        // Fallback direct write if rename across mount fails
        try (OutputStreamWriter w = new OutputStreamWriter(
                new FileOutputStream(file), StandardCharsets.UTF_8)) {
            w.write("# Yakuza Kenzan! Android overlay settings (auto-synced with in-game menu)\n");
            for (Map.Entry<String, String> e : merged.entrySet()) {
                w.write(e.getKey());
                w.write('=');
                w.write(e.getValue());
                w.write('\n');
            }
            w.flush();
            //noinspection ResultOfMethodCallIgnored
            tmp.delete();
            return true;
        } catch (Exception e) {
            Log.e(TAG, "Failed writing ini directly: " + e.getMessage());
            return false;
        }
    }

    public static String getVal(Map<String, String> ini, String key, String fallback) {
        String v = ini.get(key);
        if (v == null || v.isEmpty()) return fallback;
        // Normalize "720p" -> "1" for render scale display
        if ("PS3RECOMP_RENDER_SCALE".equals(key)) {
            if ("720p".equalsIgnoreCase(v) || "native".equalsIgnoreCase(v)) return "1";
            if ("1080p".equalsIgnoreCase(v)) return "1.5";
            if ("1440p".equalsIgnoreCase(v)) return "2";
            if ("4k".equalsIgnoreCase(v) || "2160p".equalsIgnoreCase(v)) return "3";
        }
        return v;
    }

    // Touch preferences helpers
    public static SharedPreferences touchPrefs(Context ctx) {
        return ctx.getSharedPreferences(TOUCH_PREFS, Context.MODE_PRIVATE);
    }

    public static boolean isTouchEnabled(Context ctx) {
        return touchPrefs(ctx).getBoolean(KEY_TOUCH_ENABLED, true);
    }

    public static boolean isFloatingSticks(Context ctx) {
        return touchPrefs(ctx).getBoolean(KEY_FLOATING_STICKS, true);
    }

    public static boolean isHapticsEnabled(Context ctx) {
        return touchPrefs(ctx).getBoolean(KEY_HAPTICS, true);
    }

    public static boolean isShowL3R3(Context ctx) {
        return touchPrefs(ctx).getBoolean(KEY_SHOW_L3R3, true);
    }

    public static int getTouchOpacity(Context ctx) {
        int v = touchPrefs(ctx).getInt(KEY_OPACITY, 72);
        return Math.max(20, Math.min(100, v));
    }

    public static int getTouchScale(Context ctx) {
        int v = touchPrefs(ctx).getInt(KEY_SCALE, 100);
        return Math.max(75, Math.min(135, v));
    }

    public static void resetCustomLayout(Context ctx) {
        SharedPreferences sp = touchPrefs(ctx);
        SharedPreferences.Editor ed = sp.edit();
        List<String> toRemove = new ArrayList<>();
        for (String k : sp.getAll().keySet()) {
            if (k.startsWith("layout_")) toRemove.add(k);
        }
        for (String k : toRemove) ed.remove(k);
        ed.apply();
    }

    public static long getDirSizeBytes(File dir) {
        if (dir == null || !dir.exists()) return 0L;
        if (dir.isFile()) return dir.length();
        long sum = 0L;
        File[] children = dir.listFiles();
        if (children != null) {
            for (File c : children) {
                sum += getDirSizeBytes(c);
            }
        }
        return sum;
    }

    public static int countFiles(File dir) {
        if (dir == null || !dir.isDirectory()) return 0;
        int n = 0;
        File[] children = dir.listFiles();
        if (children != null) {
            for (File c : children) {
                if (c.isFile()) n++;
                else if (c.isDirectory()) n += countFiles(c);
            }
        }
        return n;
    }

    public static boolean deleteChildren(File dir) {
        if (dir == null || !dir.isDirectory()) return false;
        boolean ok = true;
        File[] children = dir.listFiles();
        if (children != null) {
            for (File c : children) {
                if (!deleteRecursive(c)) ok = false;
            }
        }
        return ok;
    }

    public static boolean deleteRecursive(File f) {
        if (f == null || !f.exists()) return true;
        if (f.isDirectory()) {
            File[] children = f.listFiles();
            if (children != null) {
                for (File c : children) deleteRecursive(c);
            }
        }
        return f.delete();
    }

    public static String formatBytes(long bytes) {
        if (bytes < 1024) return bytes + " B";
        double kb = bytes / 1024.0;
        if (kb < 1024.0) return String.format(Locale.US, "%.1f KB", kb);
        double mb = kb / 1024.0;
        if (mb < 1024.0) return String.format(Locale.US, "%.1f MB", mb);
        return String.format(Locale.US, "%.2f GB", mb / 1024.0);
    }
}
