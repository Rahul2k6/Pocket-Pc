package com.pocketpc.app;

import android.app.Activity;
import android.content.Intent;
import android.graphics.Color;
import android.graphics.Typeface;
import android.media.AudioManager;
import android.net.Uri;
import android.os.Bundle;
import android.text.TextUtils;
import android.view.View;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.util.Arrays;
import java.util.List;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

public class MainActivity extends Activity {

    private static final int REQUEST_PICK_EXE = 1001;

    private WineRunner runner;
    private ExecutorService executor;
    private TextView logView;
    private ScrollView scrollView;
    private EditText commandInput;
    private CheckBox debugCheck;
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

        LinearLayout controlsRow = new LinearLayout(this);
        controlsRow.setOrientation(LinearLayout.HORIZONTAL);
        controlsRow.setPadding(0, dp(4), 0, dp(8));

        debugCheck = new CheckBox(this);
        debugCheck.setText("WINEDEBUG=+err,+warn");
        debugCheck.setTextColor(Color.LTGRAY);
        btnKill = makeButton("Kill Server");
        btnReset = makeButton("Reset Prefix");

        controlsRow.addView(debugCheck, new LinearLayout.LayoutParams(
                0, LinearLayout.LayoutParams.WRAP_CONTENT, 1.4f));
        controlsRow.addView(btnKill, new LinearLayout.LayoutParams(
                0, LinearLayout.LayoutParams.WRAP_CONTENT, 0.8f));
        controlsRow.addView(btnReset, new LinearLayout.LayoutParams(
                0, LinearLayout.LayoutParams.WRAP_CONTENT, 0.8f));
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
            setBusy(true);
            executor.execute(() -> runner.killServer(new WineRunner.OutputListener() {
                @Override
                public void onLog(String line) {
                    appendLog(line);
                }

                @Override
                public void onFinished(int exitCode) {
                    appendLog("[wineserver -k exit " + exitCode + "]\n");
                    runOnUiThread(() -> setBusy(false));
                }
            }));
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

    private void openExePicker() {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("*/*");
        startActivityForResult(intent, REQUEST_PICK_EXE);
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);

        if (requestCode != REQUEST_PICK_EXE) {
            return;
        }

        if (resultCode != RESULT_OK || data == null || data.getData() == null) {
            setBusy(false);
            return;
        }

        copyAndOpenExe(data.getData());
    }

    private void copyAndOpenExe(Uri selectedFile) {
        setBusy(true);
        appendLog("Copying selected file into Pocket-Pc...");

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
                runGuiOnExecutor(exeFile.getAbsolutePath(), dbg);
            } catch (Exception e) {
                appendLog("ERROR importing EXE: " + e.getMessage());
                runOnUiThread(() -> setBusy(false));
            }
        });
    }

    private void launchGui(String program) {
        setBusy(true);
        String dbg = debugCheck.isChecked() ? "+err,+warn" : "-all";
        executor.execute(() -> runGuiOnExecutor(program, dbg));
    }

    private void runGuiOnExecutor(String program, String dbg) {
        WineRunner.OutputListener listener = new WineRunner.OutputListener() {
            @Override
            public void onLog(String line) {
                appendLog(line);
            }

            @Override
            public void onFinished(int exitCode) {
                appendLog("[GUI exit code " + exitCode + "]\n");
                runOnUiThread(() -> setBusy(false));
            }
        };
        if (!runner.ensureX11Started(listener)) {
            listener.onFinished(-1);
            return;
        }
        runOnUiThread(() -> startActivity(new Intent(MainActivity.this, com.termux.x11.MainActivity.class)));
        runner.runWine(
                Arrays.asList("explorer.exe", "/desktop=shell,1280x720", program),
                dbg,
                true,
                listener);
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
        btnKill.setEnabled(!busy);
        btnReset.setEnabled(!busy);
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
