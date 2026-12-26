package com.kenzanrecomp.android;

import android.app.Activity;
import android.app.AlertDialog;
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

import java.io.BufferedReader;
import java.io.File;
import java.io.FileReader;

public class SetupActivity extends Activity {

    private TextView statusText;
    private Button launchBtn;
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
        sub.setPadding(0, dp(2), 0, dp(14));
        root.addView(sub);

        statusText = new TextView(this);
        statusText.setTextColor(Color.parseColor("#E0E0E0"));
        statusText.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14);
        statusText.setLineSpacing(dp(2), 1.0f);
        statusText.setPadding(dp(14), dp(12), dp(14), dp(12));
        statusText.setBackgroundColor(Color.parseColor("#1E1E24"));
        root.addView(statusText);

        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(0, dp(16), 0, dp(8));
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
        row2.setPadding(0, dp(4), 0, dp(8));
        root.addView(row2);

        permBtn = makeButton("Grant All-Files Access (/sdcard/Kenzan)", "#2E7D32");
        permBtn.setOnClickListener(v -> requestStoragePermission());
        LinearLayout.LayoutParams lp3 = new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1.4f);
        lp3.rightMargin = dp(10);
        row2.addView(permBtn, lp3);

        Button logBtn = makeButton("View Last Log", "#455A64");
        logBtn.setOnClickListener(v -> showLastLog());
        LinearLayout.LayoutParams lp4 = new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1.0f);
        row2.addView(logBtn, lp4);

        TextView controls = new TextView(this);
        controls.setText(
                "Controls:\n" +
                "• Bluetooth / USB Gamepad (Xbox, DualSense, DS4, Backbone, Gamesir, etc.) works automatically via SDL2.\n" +
                "• On-screen multi-touch DualShock 3 overlay is enabled by default.\n" +
                "• Tap 'HIDE TOUCH' at top-right when using a physical gamepad; tap 'MENU' to open the in-game F2 overlay."
        );
        controls.setTextColor(Color.parseColor("#B0B0B8"));
        controls.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        controls.setPadding(0, dp(10), 0, 0);
        root.addView(controls);

        setContentView(scroll);
    }

    @Override
    protected void onResume() {
        super.onResume();
        refreshStatus();
    }

    private File getPrimaryGameDir() {
        File ext = getExternalFilesDir(null);
        return new File(ext != null ? ext : getFilesDir(), "game");
    }

    private File getLogDir() {
        File ext = getExternalFilesDir(null);
        return new File(ext != null ? ext : getFilesDir(), "logs");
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
        StringBuilder sb = new StringBuilder();
        appendTail(sb, "=== last_run_err.txt ===", errFile, 8000);
        appendTail(sb, "\n=== last_run_out.txt ===", outFile, 6000);
        if (sb.length() == 0) sb.append("No logs found yet at ").append(getLogDir().getAbsolutePath());

        TextView tv = new TextView(this);
        tv.setText(sb.toString());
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
                .show();
    }

    private void appendTail(StringBuilder sb, String header, File file, int maxChars) {
        if (!file.isFile()) return;
        StringBuilder content = new StringBuilder();
        try (BufferedReader br = new BufferedReader(new FileReader(file))) {
            String line;
            while ((line = br.readLine()) != null) {
                content.append(line).append('\n');
            }
        } catch (Exception e) {
            content.append("Error reading file: ").append(e.getMessage());
        }
        sb.append(header).append('\n');
        if (content.length() > maxChars) {
            sb.append("...(truncated)...\n").append(content.substring(content.length() - maxChars));
        } else {
            sb.append(content);
        }
    }

    private Button makeButton(String text, String hexColor) {
        Button b = new Button(this);
        b.setText(text);
        b.setTextColor(Color.WHITE);
        b.setBackgroundColor(Color.parseColor(hexColor));
        b.setAllCaps(false);
        b.setPadding(dp(14), dp(12), dp(14), dp(12));
        return b;
    }

    private int dp(int v) {
        return (int) (v * getResources().getDisplayMetrics().density + 0.5f);
    }
}
