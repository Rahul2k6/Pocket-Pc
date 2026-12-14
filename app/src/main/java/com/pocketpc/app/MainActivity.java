package com.pocketpc.app;

import android.Manifest;
import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.graphics.Typeface;
import android.media.AudioManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.provider.DocumentsContract;
import android.provider.Settings;
import android.text.TextUtils;
import android.view.View;
import android.view.ViewGroup;
import android.widget.AdapterView;
import android.widget.ArrayAdapter;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ListView;
import android.widget.ScrollView;
import android.widget.Spinner;
import android.widget.TextView;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;
import java.util.Locale;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

public class MainActivity extends Activity {

    private static final int REQUEST_PICK_EXE = 1001;
    private static final int REQUEST_ALL_FILES = 1002;
    private static final int REQUEST_STORAGE_PERM = 1003;
    private static final String PREFS_NAME = "pocketpc_prefs";
    private static final String KEY_RES_IDX = "scale_res_idx";
    private static final String KEY_GPU_SAVER = "gpu_saver";
    private static final String KEY_STRETCH = "display_stretch";
    private static final String KEY_LAST_DIR = "last_browse_dir";

    private static final String[] SCALE_LABELS = {
            "540p Balanced (960x540)",
            "720p HD (1280x720)",
            "450p Fast (800x450)",
            "360p Max FPS (640x360)",
            "Native (Phone Screen)"
    };
    private static final String[] SCALE_VALUES = {
            "960x540",
            "1280x720",
            "800x450",
            "640x360",
            "native"
    };

    private WineRunner runner;
    private ExecutorService executor;
    private TextView logView;
    private ScrollView scrollView;
    private EditText commandInput;
    private CheckBox debugCheck;
    private CheckBox gpuSaverCheck;
    private CheckBox stretchCheck;
    private Spinner resolutionSpinner;
    private Button btnVersion;
    private Button btnCmdTest;
    private Button btnWinecfg;
    private Button btnWinemine;
    private Button btnSelectExe;
    private Button btnRunCustom;
    private Button btnKill;
    private Button btnReset;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        setVolumeControlStream(AudioManager.STREAM_MUSIC);

        runner = new WineRunner(this);
        executor = Executors.newSingleThreadExecutor();

        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(Color.parseColor("#121316"));
        int padding = dp(12);
        root.setPadding(padding, padding, padding, padding);

        TextView title = new TextView(this);
        title.setText("Pocket-Pc — Wine ARM64 + X11");
        title.setTextColor(Color.WHITE);
        title.setTextSize(18f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        root.addView(title);

        LinearLayout testRow = new LinearLayout(this);
        testRow.setOrientation(LinearLayout.HORIZONTAL);
        testRow.setPadding(0, dp(8), 0, dp(4));

        btnVersion = makeButton("1. wine --version");
        btnCmdTest = makeButton("2. cmd echo test");
        testRow.addView(btnVersion, new LinearLayout.LayoutParams(
                0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        testRow.addView(btnCmdTest, new LinearLayout.LayoutParams(
                0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        root.addView(testRow);

        LinearLayout rowGui = new LinearLayout(this);
        rowGui.setOrientation(LinearLayout.HORIZONTAL);
        rowGui.setPadding(0, 0, 0, dp(4));

        btnWinecfg = makeButton("3. GUI: winecfg");
        btnWinemine = makeButton("4. GUI: winemine");
        rowGui.addView(btnWinecfg, new LinearLayout.LayoutParams(
                0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        rowGui.addView(btnWinemine, new LinearLayout.LayoutParams(
                0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        root.addView(rowGui);

        btnSelectExe = makeButton("Choose Windows EXE");
        root.addView(btnSelectExe);

        SharedPreferences uiPrefs = getSharedPreferences(PREFS_NAME, MODE_PRIVATE);

        LinearLayout scaleRow = new LinearLayout(this);
        scaleRow.setOrientation(LinearLayout.HORIZONTAL);
        scaleRow.setPadding(0, dp(4), 0, dp(2));

        TextView scaleLabel = new TextView(this);
        scaleLabel.setText("Scale: ");
        scaleLabel.setTextColor(Color.LTGRAY);
        scaleRow.addView(scaleLabel);

        resolutionSpinner = new Spinner(this);
        ArrayAdapter<String> scaleAdapter = new ArrayAdapter<String>(
                this, android.R.layout.simple_spinner_item, SCALE_LABELS) {
            @Override
            public View getView(int position, View convertView, ViewGroup parent) {
                TextView tv = (TextView) super.getView(position, convertView, parent);
                tv.setTextColor(Color.WHITE);
                return tv;
            }

            @Override
            public View getDropDownView(int position, View convertView, ViewGroup parent) {
                TextView tv = (TextView) super.getDropDownView(position, convertView, parent);
                tv.setBackgroundColor(Color.parseColor("#1A1D24"));
                tv.setTextColor(Color.WHITE);
                tv.setPadding(dp(12), dp(10), dp(12), dp(10));
                return tv;
            }
        };
        scaleAdapter.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item);
        resolutionSpinner.setAdapter(scaleAdapter);
        int savedIdx = uiPrefs.getInt(KEY_RES_IDX, 0);
        if (savedIdx >= 0 && savedIdx < SCALE_VALUES.length) {
            resolutionSpinner.setSelection(savedIdx);
        }
        resolutionSpinner.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
            @Override
            public void onItemSelected(AdapterView<?> parent, View view, int pos, long id) {
                if (view instanceof TextView) {
                    ((TextView) view).setTextColor(Color.WHITE);
                }
                uiPrefs.edit().putInt(KEY_RES_IDX, pos).apply();
            }

            @Override
            public void onNothingSelected(AdapterView<?> parent) {
            }
        });
        scaleRow.addView(resolutionSpinner, new LinearLayout.LayoutParams(
                0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        root.addView(scaleRow);

        LinearLayout togglesRow = new LinearLayout(this);
        togglesRow.setOrientation(LinearLayout.HORIZONTAL);
        togglesRow.setPadding(0, dp(2), 0, dp(2));

        gpuSaverCheck = new CheckBox(this);
        gpuSaverCheck.setText("GPU Saver");
        gpuSaverCheck.setTextColor(Color.LTGRAY);
        gpuSaverCheck.setChecked(uiPrefs.getBoolean(KEY_GPU_SAVER, true));
        gpuSaverCheck.setOnCheckedChangeListener((btn, checked) ->
                uiPrefs.edit().putBoolean(KEY_GPU_SAVER, checked).apply());

        stretchCheck = new CheckBox(this);
        stretchCheck.setText("Stretch");
        stretchCheck.setTextColor(Color.LTGRAY);
        stretchCheck.setChecked(uiPrefs.getBoolean(KEY_STRETCH, false));
        stretchCheck.setOnCheckedChangeListener((btn, checked) ->
                uiPrefs.edit().putBoolean(KEY_STRETCH, checked).apply());

        debugCheck = new CheckBox(this);
        debugCheck.setText("Debug");
        debugCheck.setTextColor(Color.LTGRAY);

        togglesRow.addView(gpuSaverCheck, new LinearLayout.LayoutParams(
                0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        togglesRow.addView(stretchCheck, new LinearLayout.LayoutParams(
                0, LinearLayout.LayoutParams.WRAP_CONTENT, 0.9f));
        togglesRow.addView(debugCheck, new LinearLayout.LayoutParams(
                0, LinearLayout.LayoutParams.WRAP_CONTENT, 0.9f));
        root.addView(togglesRow);

        LinearLayout controlsRow = new LinearLayout(this);
        controlsRow.setOrientation(LinearLayout.HORIZONTAL);
        controlsRow.setPadding(0, dp(2), 0, dp(8));

        btnKill = makeButton("Kill Server");
        btnReset = makeButton("Reset Prefix");

        controlsRow.addView(btnKill, new LinearLayout.LayoutParams(
                0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        controlsRow.addView(btnReset, new LinearLayout.LayoutParams(
                0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        root.addView(controlsRow);

        LinearLayout commandRow = new LinearLayout(this);
        commandRow.setOrientation(LinearLayout.HORIZONTAL);
        commandRow.setPadding(0, 0, 0, dp(8));

        commandInput = new EditText(this);
        commandInput.setHint("cmd.exe /c ver");
        commandInput.setText("cmd.exe /c ver");
        commandInput.setTextColor(Color.WHITE);
        commandInput.setHintTextColor(Color.GRAY);
        commandInput.setSingleLine(true);

        btnRunCustom = makeButton("Run");
        commandRow.addView(commandInput, new LinearLayout.LayoutParams(
                0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        commandRow.addView(btnRunCustom);
        root.addView(commandRow);

        scrollView = new ScrollView(this);
        scrollView.setBackgroundColor(Color.parseColor("#0B0C0E"));

        logView = new TextView(this);
        logView.setTypeface(Typeface.MONOSPACE);
        logView.setTextSize(12f);
        logView.setTextColor(Color.parseColor("#D6F5D6"));
        logView.setPadding(dp(8), dp(8), dp(8), dp(8));
        logView.setTextIsSelectable(true);
        logView.setText("Ready. Try [3. GUI: winecfg], [4. GUI: winemine], or [Choose Windows EXE]!\n");

        scrollView.addView(logView);
        root.addView(scrollView, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f));

        setContentView(root);

        btnVersion.setOnClickListener(v -> executeWine(Arrays.asList("--version"), false));
        btnCmdTest.setOnClickListener(v -> executeWine(Arrays.asList(
                "cmd.exe", "/c", "echo Hello from Wine ARM64!"), false));
        btnWinecfg.setOnClickListener(v -> launchGui("winecfg.exe"));
        btnWinemine.setOnClickListener(v -> launchGui("winemine.exe"));
        btnSelectExe.setOnClickListener(v -> openExePicker());

        btnRunCustom.setOnClickListener(v -> {
            String command = commandInput.getText().toString().trim();
            if (!TextUtils.isEmpty(command)) {
                executeWine(Arrays.asList(command.split("\\s+")), false);
            }
        });

        btnKill.setOnClickListener(v -> {
            new Thread(() -> runner.killServer(new WineRunner.OutputListener() {
                @Override
                public void onLog(String line) {
                    appendLog(line);
                }

                @Override
                public void onFinished(int exitCode) {
                    appendLog("[wineserver -k exit " + exitCode + "]\n");
                    runOnUiThread(() -> setBusy(false));
                }
            })).start();
        });

        btnReset.setOnClickListener(v -> {
            setBusy(true);
            executor.execute(() -> {
                runner.resetPrefix();
                appendLog("Reset wineprefix & tmp.");
                runOnUiThread(() -> setBusy(false));
            });
        });
    }

    private boolean hasStorageAccess() {
        if (Build.VERSION.SDK_INT >= 30) {
            return Environment.isExternalStorageManager();
        }
        return checkSelfPermission(Manifest.permission.READ_EXTERNAL_STORAGE) == PackageManager.PERMISSION_GRANTED
                && checkSelfPermission(Manifest.permission.WRITE_EXTERNAL_STORAGE) == PackageManager.PERMISSION_GRANTED;
    }

    private void openExePicker() {
        if (hasStorageAccess()) {
            openFolderBrowser(getStartBrowseDir());
            return;
        }
        if (Build.VERSION.SDK_INT >= 30) {
            new AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                    .setTitle("Storage Access for Game Folders")
                    .setMessage("Grant 'All files access' so Pocket-Pc can run PC games directly from their /sdcard/ folder without copying gigabytes of data.")
                    .setPositiveButton("Grant Access", (d, w) -> {
                        try {
                            Intent i = new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION);
                            i.setData(Uri.parse("package:" + getPackageName()));
                            startActivityForResult(i, REQUEST_ALL_FILES);
                        } catch (Exception e) {
                            Intent i = new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION);
                            startActivityForResult(i, REQUEST_ALL_FILES);
                        }
                    })
                    .setNeutralButton("Single-EXE Picker", (d, w) -> openSystemPicker())
                    .setNegativeButton("Cancel", null)
                    .show();
        } else {
            requestPermissions(
                    new String[]{
                            Manifest.permission.READ_EXTERNAL_STORAGE,
                            Manifest.permission.WRITE_EXTERNAL_STORAGE
                    },
                    REQUEST_STORAGE_PERM);
        }
    }

    private void openSystemPicker() {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("*/*");
        startActivityForResult(intent, REQUEST_PICK_EXE);
    }

    private File getStartBrowseDir() {
        SharedPreferences uiPrefs = getSharedPreferences(PREFS_NAME, MODE_PRIVATE);
        String saved = uiPrefs.getString(KEY_LAST_DIR, "");
        if (!TextUtils.isEmpty(saved)) {
            File f = new File(saved);
            if (f.isDirectory() && f.canRead()) {
                return f;
            }
        }
        File ext = Environment.getExternalStorageDirectory();
        return (ext != null && ext.isDirectory()) ? ext : getFilesDir();
    }

    private void openFolderBrowser(File dir) {
        File extRoot = Environment.getExternalStorageDirectory();
        File target = (dir != null && dir.isDirectory()) ? dir : extRoot;
        File[] raw = target != null ? target.listFiles() : null;
        if (raw == null) {
            appendLog("Cannot list folder: " + (target != null ? target.getAbsolutePath() : "null"));
            openSystemPicker();
            return;
        }

        List<File> dirs = new ArrayList<>();
        List<File> exes = new ArrayList<>();
        for (File f : raw) {
            if (f.getName().startsWith(".")) {
                continue;
            }
            if (f.isDirectory()) {
                dirs.add(f);
            } else {
                String lower = f.getName().toLowerCase(Locale.US);
                if (lower.endsWith(".exe") || lower.endsWith(".bat") || lower.endsWith(".msi")) {
                    exes.add(f);
                }
            }
        }
        Collections.sort(dirs, (a, b) -> a.getName().compareToIgnoreCase(b.getName()));
        Collections.sort(exes, (a, b) -> a.getName().compareToIgnoreCase(b.getName()));

        List<String> labels = new ArrayList<>();
        List<File> items = new ArrayList<>();
        File parent = target.getParentFile();
        boolean canGoUp = parent != null && parent.canRead()
                && (extRoot == null || !target.getAbsolutePath().equals(extRoot.getAbsolutePath()));
        if (canGoUp) {
            labels.add("[..] Up to " + parent.getName());
            items.add(parent);
        }
        for (File d : dirs) {
            labels.add("[DIR] " + d.getName() + "/");
            items.add(d);
        }
        for (File f : exes) {
            labels.add("[EXE] " + f.getName());
            items.add(f);
        }

        if (items.isEmpty()) {
            labels.add("(Empty folder — no subfolders or .exe files)");
        }

        TextView header = new TextView(this);
        header.setText(target.getAbsolutePath());
        header.setTextColor(Color.WHITE);
        header.setTextSize(14f);
        header.setTypeface(Typeface.DEFAULT_BOLD);
        header.setBackgroundColor(Color.parseColor("#101318"));
        header.setPadding(dp(16), dp(12), dp(16), dp(12));

        ListView listView = new ListView(this);
        listView.setBackgroundColor(Color.parseColor("#181C24"));
        ArrayAdapter<String> adapter = new ArrayAdapter<String>(
                this, android.R.layout.simple_list_item_1, labels) {
            @Override
            public View getView(int position, View convertView, ViewGroup parent) {
                TextView tv = (TextView) super.getView(position, convertView, parent);
                String text = getItem(position);
                tv.setBackgroundColor(Color.parseColor("#181C24"));
                tv.setPadding(dp(16), dp(11), dp(16), dp(11));
                tv.setTextSize(14f);
                if (text != null && text.startsWith("[EXE]")) {
                    tv.setTextColor(Color.parseColor("#A5D6A7"));
                    tv.setTypeface(Typeface.DEFAULT_BOLD);
                } else if (text != null && text.startsWith("[DIR]")) {
                    tv.setTextColor(Color.parseColor("#90CAF9"));
                    tv.setTypeface(Typeface.DEFAULT);
                } else if (text != null && text.startsWith("[..]")) {
                    tv.setTextColor(Color.parseColor("#FFD54F"));
                    tv.setTypeface(Typeface.DEFAULT_BOLD);
                } else {
                    tv.setTextColor(Color.LTGRAY);
                    tv.setTypeface(Typeface.DEFAULT);
                }
                return tv;
            }
        };
        listView.setAdapter(adapter);

        AlertDialog dialog = new AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                .setCustomTitle(header)
                .setView(listView)
                .setNeutralButton("System Picker", (d, w) -> openSystemPicker())
                .setNegativeButton("Cancel", null)
                .create();

        listView.setOnItemClickListener((parentView, view, which, id) -> {
            if (which < 0 || which >= items.size()) {
                return;
            }
            dialog.dismiss();
            File picked = items.get(which);
            if (picked.isDirectory()) {
                openFolderBrowser(picked);
            } else {
                getSharedPreferences(PREFS_NAME, MODE_PRIVATE)
                        .edit().putString(KEY_LAST_DIR, target.getAbsolutePath()).apply();
                launchExeFromFolder(picked);
            }
        });
        dialog.show();
    }

    private void launchExeFromFolder(File exeFile) {
        setBusy(true);
        File workingDir = exeFile.getParentFile();
        String dbg = debugCheck.isChecked() ? "+err,+warn" : "-all";
        appendLog("Launching in folder: " + (workingDir != null ? workingDir.getAbsolutePath() : "?"));
        executor.execute(() -> {
            String wineProgram = runner.toWinePath(exeFile);
            runGuiOnExecutor(wineProgram, workingDir, dbg, false);
        });
    }

    @Override
    public void onRequestPermissionsResult(int requestCode, String[] permissions, int[] grantResults) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults);
        if (requestCode == REQUEST_STORAGE_PERM) {
            if (hasStorageAccess()) {
                openFolderBrowser(getStartBrowseDir());
            } else {
                appendLog("Storage permission denied — falling back to single-EXE picker.");
                openSystemPicker();
            }
        }
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);

        if (requestCode == REQUEST_ALL_FILES) {
            if (hasStorageAccess()) {
                openFolderBrowser(getStartBrowseDir());
            } else {
                appendLog("All files access not granted — using single-EXE picker.");
                openSystemPicker();
            }
            return;
        }

        if (requestCode != REQUEST_PICK_EXE) {
            return;
        }

        if (resultCode != RESULT_OK || data == null || data.getData() == null) {
            setBusy(false);
            return;
        }

        copyAndOpenExe(data.getData());
    }

    private File tryResolvePrimaryDocumentFile(Uri uri) {
        try {
            if (!DocumentsContract.isDocumentUri(this, uri)) {
                return null;
            }
            if (!"com.android.externalstorage.documents".equals(uri.getAuthority())) {
                return null;
            }
            String docId = DocumentsContract.getDocumentId(uri);
            String[] split = docId.split(":", 2);
            if (split.length == 2 && "primary".equalsIgnoreCase(split[0])) {
                File f = new File(Environment.getExternalStorageDirectory(), split[1]);
                if (f.isFile() && f.canRead()) {
                    return f;
                }
            }
        } catch (Exception ignored) {
        }
        return null;
    }

    private void copyAndOpenExe(Uri selectedFile) {
        File directFile = tryResolvePrimaryDocumentFile(selectedFile);
        if (directFile != null) {
            launchExeFromFolder(directFile);
            return;
        }

        setBusy(true);
        appendLog("Copying single file into Pocket-Pc (no direct path available)...");

        String dbg = debugCheck.isChecked() ? "+err,+warn" : "-all";
        executor.execute(() -> {
            File homeDir = new File(getFilesDir(), "home");
            File exeFile = new File(homeDir, "imported-app.exe");

            try {
                if (!homeDir.isDirectory() && !homeDir.mkdirs()) {
                    throw new Exception("Could not create app home directory.");
                }

                InputStream input = getContentResolver().openInputStream(selectedFile);
                if (input == null) {
                    throw new Exception("Could not open the selected file.");
                }

                try (InputStream source = input;
                     FileOutputStream destination = new FileOutputStream(exeFile)) {
                    byte[] buffer = new byte[8192];
                    int bytesRead;

                    while ((bytesRead = source.read(buffer)) != -1) {
                        destination.write(buffer, 0, bytesRead);
                    }
                }

                appendLog("Copied to: " + exeFile.getAbsolutePath());
                runGuiOnExecutor(exeFile.getAbsolutePath(), homeDir, dbg, false);
            } catch (Exception e) {
                appendLog("ERROR importing EXE: " + e.getMessage());
                runOnUiThread(() -> setBusy(false));
            }
        });
    }

    private void launchGui(String program) {
        setBusy(true);
        String dbg = debugCheck.isChecked() ? "+err,+warn" : "-all";
        executor.execute(() -> runGuiOnExecutor(program, null, dbg, true));
    }

    private void runGuiOnExecutor(String program, File workingDir, String dbg, boolean useVirtualDesktop) {
        WineRunner.OutputListener listener = new WineRunner.OutputListener() {
            @Override
            public void onLog(String line) {
                appendLog(line);
            }

            @Override
            public void onFinished(int exitCode) {
                appendLog("[GUI exit code " + exitCode + "]\n");
                runOnUiThread(() -> {
                    setBusy(false);
                    Intent back = new Intent(MainActivity.this, MainActivity.class);
                    back.addFlags(Intent.FLAG_ACTIVITY_REORDER_TO_FRONT | Intent.FLAG_ACTIVITY_SINGLE_TOP);
                    startActivity(back);
                });
            }
        };
        SharedPreferences uiPrefs = getSharedPreferences(PREFS_NAME, MODE_PRIVATE);
        int idx = uiPrefs.getInt(KEY_RES_IDX, 0);
        String resPreset = (idx >= 0 && idx < SCALE_VALUES.length) ? SCALE_VALUES[idx] : "960x540";
        boolean gpuSaver = uiPrefs.getBoolean(KEY_GPU_SAVER, true);
        boolean stretch = uiPrefs.getBoolean(KEY_STRETCH, false);
        runner.applyDisplayProfile(resPreset, stretch);
        runner.setGpuSaverEnabled(gpuSaver);

        if (!runner.ensureX11Started(listener)) {
            listener.onFinished(-1);
            return;
        }
        runOnUiThread(() -> startActivity(new Intent(MainActivity.this, com.termux.x11.MainActivity.class)));
        try {
            Thread.sleep(700);
        } catch (InterruptedException ignored) {
        }
        String desktopRes = "native".equals(resPreset) ? "1280x720" : resPreset;
        appendLog("Scale: " + resPreset + " | Stretch: " + (stretch ? "ON" : "OFF") + " | GPU Saver: " + (gpuSaver ? "ON" : "OFF"));
        List<String> cmd = useVirtualDesktop
                ? Arrays.asList("explorer.exe", "/desktop=shell," + desktopRes, program)
                : Arrays.asList(program);
        runner.runWine(cmd, workingDir, dbg, true, listener);
    }

    private void executeWine(List<String> args, boolean withX11) {
        setBusy(true);
        String dbg = debugCheck.isChecked() ? "+err,+warn" : "-all";
        executor.execute(() -> runner.runWine(args, dbg, withX11, new WineRunner.OutputListener() {
            @Override
            public void onLog(String line) {
                appendLog(line);
            }

            @Override
            public void onFinished(int exitCode) {
                appendLog("[exit code " + exitCode + "]\n");
                runOnUiThread(() -> setBusy(false));
            }
        }));
    }

    private void appendLog(String line) {
        runOnUiThread(() -> {
            logView.append(line + "\n");
            scrollView.post(() -> scrollView.fullScroll(View.FOCUS_DOWN));
        });
    }

    private void setBusy(boolean busy) {
        btnVersion.setEnabled(!busy);
        btnCmdTest.setEnabled(!busy);
        btnWinecfg.setEnabled(!busy);
        btnWinemine.setEnabled(!busy);
        btnSelectExe.setEnabled(!busy);
        btnRunCustom.setEnabled(!busy);
        btnKill.setEnabled(true);
        btnKill.setText(busy ? "Stop Game / Kill" : "Kill Server");
        btnReset.setEnabled(!busy);
        resolutionSpinner.setEnabled(!busy);
        gpuSaverCheck.setEnabled(!busy);
        stretchCheck.setEnabled(!busy);
        debugCheck.setEnabled(!busy);
    }

    private Button makeButton(String text) {
        Button button = new Button(this);
        button.setText(text);
        button.setAllCaps(false);
        return button;
    }

    private int dp(int value) {
        return Math.round(value * getResources().getDisplayMetrics().density);
    }

    @Override
    protected void onDestroy() {
        super.onDestroy();
        executor.shutdownNow();
    }
}
