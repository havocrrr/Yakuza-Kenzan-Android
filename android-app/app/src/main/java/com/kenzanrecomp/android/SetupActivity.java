package com.kenzanrecomp.android;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.graphics.Color;
import android.graphics.Typeface;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.provider.Settings;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;

public class SetupActivity extends Activity {
    private static final int REQUEST_CODE_DRIVE_LOG = 1001;

    private TextView statusText;
    private TextView driveStatusText;
    private Button launchBtn;
    private Button driveLinkBtn;
    private Button permBtn;
    private String detectedRoot;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE);
        super.onCreate(savedInstanceState);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);

        ScrollView scroll = new ScrollView(this);
        scroll.setBackgroundColor(Color.parseColor("#121216"));

        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(dp(24), dp(20), dp(24), dp(24));
        scroll.addView(root);

        TextView title = new TextView(this);
        title.setText("Ryu ga Gotoku Kenzan!  (Android S23 • 30 FPS)");
        title.setTextColor(Color.parseColor("#F5E6C8"));
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 22);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        root.addView(title);

        TextView sub = new TextView(this);
        sub.setText("Static Recompilation • arm64-v8a • Vulkan • Gamepad + Multi-Touch");
        sub.setTextColor(Color.parseColor("#C62828"));
        sub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        sub.setPadding(0, dp(2), 0, dp(12));
        root.addView(sub);

        statusText = new TextView(this);
        statusText.setTextColor(Color.parseColor("#E0E0E0"));
        statusText.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        statusText.setLineSpacing(dp(2), 1.0f);
        statusText.setPadding(dp(14), dp(10), dp(14), dp(10));
        statusText.setBackgroundColor(Color.parseColor("#1E1E24"));
        root.addView(statusText);

        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(0, dp(14), 0, dp(8));
        root.addView(row);

        launchBtn = makeButton("Launch Game (30 FPS)", "#B71C1C");
        launchBtn.setOnClickListener(v -> startGame(detectedRoot));
        LinearLayout.LayoutParams lp1 = new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1.4f);
        lp1.rightMargin = dp(10);
        row.addView(launchBtn, lp1);

        Button launchAnyway = makeButton("Launch Anyway", "#37474F");
        launchAnyway.setOnClickListener(v -> startGame(detectedRoot != null ? detectedRoot : getPrimaryGameDir().getAbsolutePath()));
        LinearLayout.LayoutParams lp2 = new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1.0f);
        row.addView(launchAnyway, lp2);

        LinearLayout row2 = new LinearLayout(this);
        row2.setOrientation(LinearLayout.HORIZONTAL);
        row2.setPadding(0, dp(4), 0, dp(6));
        root.addView(row2);

        driveLinkBtn = makeButton("Link Auto-Sync Log (Drive)", "#1565C0");
        driveLinkBtn.setOnClickListener(v -> linkDriveLogFile());
        LinearLayout.LayoutParams d1 = new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1.3f);
        d1.rightMargin = dp(8);
        row2.addView(driveLinkBtn, d1);

        Button driveSendBtn = makeButton("Send Log to Drive", "#00695C");
        driveSendBtn.setOnClickListener(v -> sendLogToDrive());
        LinearLayout.LayoutParams d2 = new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1.0f);
        d2.rightMargin = dp(8);
        row2.addView(driveSendBtn, d2);

        Button logBtn = makeButton("View Last Log", "#455A64");
        logBtn.setOnClickListener(v -> showLastLog());
        LinearLayout.LayoutParams d3 = new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 0.9f);
        row2.addView(logBtn, d3);

        driveStatusText = new TextView(this);
        driveStatusText.setTextColor(Color.parseColor("#B0BEC5"));
        driveStatusText.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        driveStatusText.setPadding(dp(4), dp(2), dp(4), dp(8));
        root.addView(driveStatusText);

        permBtn = makeButton("Grant All-Files Access (/sdcard/Kenzan)", "#2E7D32");
        permBtn.setOnClickListener(v -> requestStoragePermission());
        LinearLayout.LayoutParams pLp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        pLp.bottomMargin = dp(8);
        root.addView(permBtn, pLp);

        TextView controls = new TextView(this);
        controls.setText(
                "Controls:\n" +
                "• Bluetooth / USB Gamepad (Xbox, DualSense, DS4, Backbone, Gamesir, etc.) works automatically via SDL2.\n" +
                "• On-screen multi-touch DualShock 3 overlay is enabled by default.\n" +
                "• Tap 'HIDE TOUCH' at top-right when using a physical gamepad; tap 'MENU' to open the in-game F2 overlay."
        );
        controls.setTextColor(Color.parseColor("#B0B0B8"));
        controls.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        controls.setPadding(0, dp(6), 0, 0);
        root.addView(controls);

        setContentView(scroll);
    }

    @Override
    protected void onResume() {
        super.onResume();
        refreshStatus();
        refreshDriveStatus();
        DriveLogSync.syncIfNeededAsync(this, false, () -> runOnUiThread(this::refreshDriveStatus));
    }

    private File getPrimaryGameDir() {
        File ext = getExternalFilesDir(null);
        return new File(ext != null ? ext : getFilesDir(), "game");
    }

    private File getLogDir() {
        return DriveLogSync.getLogDir(this);
    }

    private void refreshDriveStatus() {
        boolean linked = DriveLogSync.hasLinkedUri(this);
        driveStatusText.setText(DriveLogSync.getStatusText(this));
        driveStatusText.setTextColor(Color.parseColor(linked ? "#81C784" : "#B0BEC5"));
        driveLinkBtn.setText(linked ? "Drive Auto-Sync: ON (Change)" : "Link Auto-Sync Log (Drive)");
        driveLinkBtn.setBackgroundColor(Color.parseColor(linked ? "#2E7D32" : "#1565C0"));
    }

    private void linkDriveLogFile() {
        try {
            Intent i = new Intent(Intent.ACTION_CREATE_DOCUMENT);
            i.addCategory(Intent.CATEGORY_OPENABLE);
            i.setType("text/plain");
            i.putExtra(Intent.EXTRA_TITLE, DriveLogSync.COMBINED_NAME);
            i.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION
                    | Intent.FLAG_GRANT_WRITE_URI_PERMISSION
                    | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);
            startActivityForResult(i, REQUEST_CODE_DRIVE_LOG);
        } catch (Exception e) {
            Toast.makeText(this, "Could not open file picker: " + e.getMessage(), Toast.LENGTH_LONG).show();
        }
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode == REQUEST_CODE_DRIVE_LOG && resultCode == RESULT_OK && data != null && data.getData() != null) {
            Uri uri = data.getData();
            DriveLogSync.saveLinkedUri(this, uri);
            refreshDriveStatus();
            Toast.makeText(this, "Drive log auto-sync linked! Uploading latest log...", Toast.LENGTH_SHORT).show();
            DriveLogSync.syncIfNeededAsync(this, true, () -> runOnUiThread(() -> {
                refreshDriveStatus();
                Toast.makeText(this, DriveLogSync.getStatusText(this), Toast.LENGTH_SHORT).show();
            }));
        }
    }

    private void sendLogToDrive() {
        File combined = DriveLogSync.buildCombinedLogFile(this);
        if (combined == null || !combined.isFile()) {
            Toast.makeText(this, "No logs found yet. Launch the game first.", Toast.LENGTH_SHORT).show();
            return;
        }
        Intent send = new Intent(Intent.ACTION_SEND);
        send.setType("text/plain");
        send.putExtra(Intent.EXTRA_SUBJECT, DriveLogSync.COMBINED_NAME);
        send.putExtra(Intent.EXTRA_STREAM, LogFileProvider.LOG_URI);
        send.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        try {
            send.setPackage("com.google.android.apps.docs");
            if (send.resolveActivity(getPackageManager()) != null) {
                startActivity(send);
                return;
            }
        } catch (Exception ignored) {}
        send.setPackage(null);
        try {
            startActivity(Intent.createChooser(send, "Send Kenzan Log to Drive"));
        } catch (Exception e) {
            Toast.makeText(this, "Share failed: " + e.getMessage(), Toast.LENGTH_LONG).show();
        }
    }

    private void refreshStatus() {
        File primary = getPrimaryGameDir();
        if (!primary.exists()) primary.mkdirs();

        boolean hasAllFiles = Build.VERSION.SDK_INT < 30 || Environment.isExternalStorageManager();
        detectedRoot = null;

        File cand1 = new File(primary, "PS3_GAME/USRDIR");
        File cand2 = new File("/sdcard/Kenzan/PS3_GAME/USRDIR");
        if (cand1.isDirectory()) {
            detectedRoot = primary.getAbsolutePath();
        } else if (hasAllFiles && cand2.isDirectory()) {
            detectedRoot = "/sdcard/Kenzan";
        }

        StringBuilder sb = new StringBuilder();
        if (detectedRoot != null) {
            sb.append("STATUS: READY\n");
            sb.append("Detected game data at:\n  ").append(detectedRoot).append("/PS3_GAME\n\n");
            sb.append("EBOOT.elf is bundled inside this APK and extracted automatically on launch.\n");
            sb.append("Target frame rate: 30 FPS (KZ_FPS=30, 720p internal, Vulkan).");
            launchBtn.setEnabled(true);
            launchBtn.setAlpha(1.0f);
        } else {
            sb.append("STATUS: COPY GAME DATA (PS3_GAME)\n\n");
            sb.append("Your EBOOT.elf and lifted PRX modules are already built into this APK.\n");
            sb.append("Copy your dumped PS3_GAME folder into EITHER:\n\n");
            sb.append("  1) ").append(primary.getAbsolutePath()).append("/PS3_GAME\n");
            sb.append("     (no extra permission needed)\n\n");
            sb.append("  2) /sdcard/Kenzan/PS3_GAME\n");
            sb.append("     (tap 'Grant All-Files Access' below)\n\n");
            sb.append("Logs will be saved to:\n  ").append(getLogDir().getAbsolutePath());
            launchBtn.setEnabled(false);
            launchBtn.setAlpha(0.45f);
        }
        statusText.setText(sb.toString());

        permBtn.setVisibility(hasAllFiles ? View.GONE : View.VISIBLE);
    }

    private void requestStoragePermission() {
        if (Build.VERSION.SDK_INT >= 30) {
            try {
                Intent i = new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                        Uri.parse("package:" + getPackageName()));
                startActivity(i);
            } catch (Exception e) {
                startActivity(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION));
            }
        }
    }

    private void startGame(String vfsRoot) {
        Intent i = new Intent(this, KenzanActivity.class);
        if (vfsRoot != null) i.putExtra("vfs_root", vfsRoot);
        startActivity(i);
    }

    private void showLastLog() {
        File errFile = new File(getLogDir(), "last_run_err.txt");
        File outFile = new File(getLogDir(), "last_run_out.txt");
        String logText = DriveLogSync.readDisplayLog(errFile, outFile, 16000, 12000);
        if (logText.isEmpty()) logText = "No logs found yet at " + getLogDir().getAbsolutePath();
        final String copyText = logText;

        TextView tv = new TextView(this);
        tv.setText(logText);
        tv.setTextColor(Color.WHITE);
        tv.setTypeface(Typeface.MONOSPACE);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10);
        tv.setPadding(dp(12), dp(12), dp(12), dp(12));
        ScrollView sv = new ScrollView(this);
        sv.addView(tv);

        new AlertDialog.Builder(this)
                .setTitle("Last Run Logs")
                .setView(sv)
                .setPositiveButton("Close", null)
                .setNeutralButton("Copy Log", (d, w) -> {
                    ClipboardManager cm = (ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);
                    if (cm != null) {
                        cm.setPrimaryClip(ClipData.newPlainText("Kenzan Log", copyText));
                        Toast.makeText(this, "Log copied to clipboard", Toast.LENGTH_SHORT).show();
                    }
                })
                .setNegativeButton("Send to Drive", (d, w) -> sendLogToDrive())
                .show();
    }

    private Button makeButton(String text, String hexColor) {
        Button b = new Button(this);
        b.setText(text);
        b.setTextColor(Color.WHITE);
        b.setBackgroundColor(Color.parseColor(hexColor));
        b.setAllCaps(false);
        b.setPadding(dp(12), dp(11), dp(12), dp(11));
        return b;
    }

    private int dp(int v) {
        return (int) (v * getResources().getDisplayMetrics().density + 0.5f);
    }
}
