package com.kenzanrecomp.android;

import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.net.Uri;
import android.os.Build;
import android.util.Log;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;

public final class DriveLogSync {
    private static final String TAG = "KenzanDriveLog";
    private static final String PREFS = "kenzan_prefs";
    private static final String KEY_URI = "drive_log_uri";
    private static final String KEY_LAST_SYNC_MS = "drive_last_sync_ms";
    private static final String KEY_LAST_STATUS = "drive_last_sync_status";
    private static final String KEY_LAST_MTIME = "drive_last_src_mtime";

    public static final String COMBINED_NAME = "kenzan_last_log.txt";
    private static final int HEAD_LIMIT = 256 * 1024;
    private static final int TAIL_LIMIT = 512 * 1024;

    private static final Object SYNC_LOCK = new Object();
    private static volatile boolean sInFlight = false;

    private DriveLogSync() {}

    public static File getLogDir(Context ctx) {
        File ext = ctx.getExternalFilesDir(null);
        File dir = new File(ext != null ? ext : ctx.getFilesDir(), "logs");
        if (!dir.exists()) dir.mkdirs();
        return dir;
    }

    public static boolean hasLinkedUri(Context ctx) {
        SharedPreferences sp = ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
        String u = sp.getString(KEY_URI, null);
        return u != null && !u.isEmpty();
    }

    public static String getStatusText(Context ctx) {
        SharedPreferences sp = ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
        if (!hasLinkedUri(ctx)) {
            return "Drive Auto-Sync: OFF (tap 'Link Auto-Sync Log (Drive)' once to pick Google Drive)";
        }
        String status = sp.getString(KEY_LAST_STATUS, "Linked (waiting for first log)");
        return "Drive Auto-Sync: ON — " + status;
    }

    public static void saveLinkedUri(Context ctx, Uri uri) {
        if (uri == null) return;
        try {
            int flags = Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION;
            ctx.getContentResolver().takePersistableUriPermission(uri, flags);
        } catch (Throwable t) {
            Log.w(TAG, "takePersistableUriPermission warning: " + t.getMessage());
        }
        SharedPreferences sp = ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
        sp.edit()
                .putString(KEY_URI, uri.toString())
                .putLong(KEY_LAST_MTIME, 0L)
                .putString(KEY_LAST_STATUS, "Linked (sync pending...)")
                .apply();
    }

    public static File buildCombinedLogFile(Context ctx) {
        File logDir = getLogDir(ctx);
        File errFile = new File(logDir, "last_run_err.txt");
        File outFile = new File(logDir, "last_run_out.txt");
        if (!errFile.isFile() && !outFile.isFile()) {
            return null;
        }
        File combined = new File(logDir, COMBINED_NAME);
        String ts = new SimpleDateFormat("yyyy-MM-dd HH:mm:ss z", Locale.US).format(new Date());
        StringBuilder header = new StringBuilder();
        header.append("Ryu ga Gotoku Kenzan! Android Log Bundle\n");
        header.append("Captured: ").append(ts).append('\n');
        header.append("Device: ").append(Build.MANUFACTURER).append(' ').append(Build.MODEL)
                .append(" (Android ").append(Build.VERSION.RELEASE)
                .append(", SDK ").append(Build.VERSION.SDK_INT).append(")\n");
        header.append("err_bytes=").append(errFile.isFile() ? errFile.length() : 0)
                .append(" out_bytes=").append(outFile.isFile() ? outFile.length() : 0)
                .append("\n\n");

        synchronized (SYNC_LOCK) {
            try (FileOutputStream fos = new FileOutputStream(combined, false)) {
                fos.write(header.toString().getBytes(StandardCharsets.UTF_8));
                appendFileSection(fos, "=== last_run_err.txt ===", errFile);
                fos.write('\n');
                appendFileSection(fos, "=== last_run_out.txt ===", outFile);
                fos.flush();
                return combined;
            } catch (Throwable t) {
                Log.e(TAG, "Failed writing combined log", t);
                return null;
            }
        }
    }

    private static void appendFileSection(OutputStream os, String title, File file) throws Exception {
        os.write((title + "\n").getBytes(StandardCharsets.UTF_8));
        if (!file.isFile()) {
            os.write("(not created yet)\n".getBytes(StandardCharsets.UTF_8));
            return;
        }
        long len = file.length();
        if (len <= HEAD_LIMIT + TAIL_LIMIT) {
            try (InputStream in = new FileInputStream(file)) {
                copyStream(in, os);
            }
            return;
        }
        try (RandomAccessFile raf = new RandomAccessFile(file, "r")) {
            byte[] head = new byte[HEAD_LIMIT];
            int hRead = raf.read(head);
            if (hRead > 0) os.write(head, 0, hRead);
            String marker = "\n...(truncated " + (len - HEAD_LIMIT - TAIL_LIMIT) + " bytes in middle)...\n";
            os.write(marker.getBytes(StandardCharsets.UTF_8));
            raf.seek(len - TAIL_LIMIT);
            byte[] buf = new byte[16384];
            int r;
            while ((r = raf.read(buf)) > 0) {
                os.write(buf, 0, r);
            }
        }
    }

    private static void copyStream(InputStream in, OutputStream os) throws Exception {
        byte[] buf = new byte[16384];
        int r;
        while ((r = in.read(buf)) > 0) {
            os.write(buf, 0, r);
        }
    }

    public static String readDisplayLog(File errFile, File outFile, int maxErr, int maxOut) {
        StringBuilder sb = new StringBuilder();
        appendTailText(sb, "=== last_run_err.txt ===", errFile, maxErr);
        appendTailText(sb, "\n=== last_run_out.txt ===", outFile, maxOut);
        return sb.toString();
    }

    private static void appendTailText(StringBuilder sb, String header, File file, int maxChars) {
        if (!file.isFile()) return;
        sb.append(header).append('\n');
        long len = file.length();
        try (RandomAccessFile raf = new RandomAccessFile(file, "r")) {
            long start = len > maxChars ? len - maxChars : 0;
            if (start > 0) {
                sb.append("...(truncated first ").append(start).append(" bytes)...\n");
                raf.seek(start);
            }
            ByteArrayOutputStream baos = new ByteArrayOutputStream();
            byte[] buf = new byte[8192];
            int r;
            while ((r = raf.read(buf)) > 0) {
                baos.write(buf, 0, r);
            }
            sb.append(new String(baos.toByteArray(), StandardCharsets.UTF_8));
            if (sb.length() > 0 && sb.charAt(sb.length() - 1) != '\n') sb.append('\n');
        } catch (Throwable t) {
            sb.append("Error reading file: ").append(t.getMessage()).append('\n');
        }
    }

    public static void syncIfNeededAsync(Context ctx, boolean force, Runnable onDone) {
        final Context appCtx = ctx.getApplicationContext();
        SharedPreferences sp = appCtx.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
        final String uriStr = sp.getString(KEY_URI, null);
        if (uriStr == null || uriStr.isEmpty()) {
            if (onDone != null) onDone.run();
            return;
        }
        File logDir = getLogDir(appCtx);
        File errFile = new File(logDir, "last_run_err.txt");
        File outFile = new File(logDir, "last_run_out.txt");
        if (!errFile.isFile() && !outFile.isFile()) {
            if (onDone != null) onDone.run();
            return;
        }
        final long srcMtime = Math.max(
                errFile.isFile() ? errFile.lastModified() : 0L,
                outFile.isFile() ? outFile.lastModified() : 0L);
        final long lastMtime = sp.getLong(KEY_LAST_MTIME, 0L);
        if (!force && srcMtime > 0 && srcMtime == lastMtime) {
            if (onDone != null) onDone.run();
            return;
        }
        if (sInFlight) {
            return;
        }
        sInFlight = true;

        Thread t = new Thread(() -> {
            try {
                File combined = buildCombinedLogFile(appCtx);
                if (combined == null || !combined.isFile()) {
                    return;
                }
                Uri uri = Uri.parse(uriStr);
                OutputStream os = null;
                try {
                    try {
                        os = appCtx.getContentResolver().openOutputStream(uri, "wt");
                    } catch (IllegalArgumentException e) {
                        os = appCtx.getContentResolver().openOutputStream(uri, "w");
                    }
                    if (os == null) {
                        throw new IllegalStateException("openOutputStream returned null");
                    }
                    try (InputStream in = new FileInputStream(combined)) {
                        copyStream(in, os);
                    }
                    os.flush();
                } finally {
                    if (os != null) {
                        try {
                            os.close();
                        } catch (Throwable ignored) {}
                    }
                }
                long now = System.currentTimeMillis();
                String clock = new SimpleDateFormat("HH:mm:ss", Locale.US).format(new Date(now));
                long kb = Math.max(1L, (combined.length() + 512L) / 1024L);
                appCtx.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit()
                        .putLong(KEY_LAST_MTIME, srcMtime)
                        .putLong(KEY_LAST_SYNC_MS, now)
                        .putString(KEY_LAST_STATUS, "Synced " + clock + " (" + kb + " KB)")
                        .apply();
                Log.i(TAG, "Auto-synced log to Drive URI (" + combined.length() + " bytes)");
            } catch (Throwable err) {
                String msg = err.getMessage();
                if (msg == null || msg.isEmpty()) msg = err.getClass().getSimpleName();
                Log.w(TAG, "Drive log sync failed: " + msg);
                appCtx.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit()
                        .putString(KEY_LAST_STATUS, "Sync error: " + msg + " (tap Link Auto-Sync again)")
                        .apply();
            } finally {
                sInFlight = false;
                if (onDone != null) onDone.run();
            }
        }, "KenzanDriveLogSync");
        t.setDaemon(true);
        t.start();
    }
}
