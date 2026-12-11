package com.pocketpc.app;

import android.app.Activity;
import android.content.Intent;
import android.graphics.Color;
import android.graphics.Typeface;
import android.os.Bundle;
import android.text.TextUtils;
import android.view.View;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.util.Arrays;
import java.util.List;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

public class MainActivity extends Activity {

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
    private Button btnRunCustom;
    private Button btnKill;
    private Button btnReset;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        runner = new WineRunner(this);
        executor = Executors.newSingleThreadExecutor();

        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(Color.parseColor("#121316"));
        int pad = dp(12);
        root.setPadding(pad, pad, pad, pad);

        TextView title = new TextView(this);
        title.setText("Pocket-Pc — Wine ARM64 + X11");
        title.setTextColor(Color.WHITE);
        title.setTextSize(18f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        root.addView(title);

        LinearLayout row1 = new LinearLayout(this);
        row1.setOrientation(LinearLayout.HORIZONTAL);
        row1.setPadding(0, dp(8), 0, dp(4));

        btnVersion = makeButton("1. wine --version");
        btnCmdTest = makeButton("2. cmd echo test");
        row1.addView(btnVersion, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        row1.addView(btnCmdTest, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        root.addView(row1);

        LinearLayout rowGui = new LinearLayout(this);
        rowGui.setOrientation(LinearLayout.HORIZONTAL);
        rowGui.setPadding(0, 0, 0, dp(4));

        btnWinecfg = makeButton("3. GUI: winecfg");
        btnWinemine = makeButton("4. GUI: winemine");
        rowGui.addView(btnWinecfg, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        rowGui.addView(btnWinemine, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        root.addView(rowGui);

        LinearLayout row2 = new LinearLayout(this);
        row2.setOrientation(LinearLayout.HORIZONTAL);
        row2.setPadding(0, 0, 0, dp(8));

        debugCheck = new CheckBox(this);
        debugCheck.setText("WINEDEBUG=+err,+warn");
        debugCheck.setTextColor(Color.LTGRAY);
        btnKill = makeButton("Kill Server");
        btnReset = makeButton("Reset Prefix");
        row2.addView(debugCheck, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1.4f));
        row2.addView(btnKill, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 0.8f));
        row2.addView(btnReset, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 0.8f));
        root.addView(row2);

        LinearLayout cmdRow = new LinearLayout(this);
        cmdRow.setOrientation(LinearLayout.HORIZONTAL);
        cmdRow.setPadding(0, 0, 0, dp(8));

        commandInput = new EditText(this);
        commandInput.setHint("cmd.exe /c ver");
        commandInput.setText("cmd.exe /c ver");
        commandInput.setTextColor(Color.WHITE);
        commandInput.setHintTextColor(Color.GRAY);
        commandInput.setSingleLine(true);

        btnRunCustom = makeButton("Run");
        cmdRow.addView(commandInput, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        cmdRow.addView(btnRunCustom);
        root.addView(cmdRow);

        scrollView = new ScrollView(this);
        scrollView.setBackgroundColor(Color.parseColor("#0B0C0E"));
        logView = new TextView(this);
        logView.setTypeface(Typeface.MONOSPACE);
        logView.setTextSize(12f);
        logView.setTextColor(Color.parseColor("#D6F5D6"));
        logView.setPadding(dp(8), dp(8), dp(8), dp(8));
        logView.setTextIsSelectable(true);
        logView.setText("Ready. Try [3. GUI: winecfg] or [4. GUI: winemine]!\n");
        scrollView.addView(logView);
        root.addView(scrollView, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f));

        setContentView(root);

        btnVersion.setOnClickListener(v -> executeWine(Arrays.asList("--version"), false));
        btnCmdTest.setOnClickListener(v -> executeWine(Arrays.asList("cmd.exe", "/c", "echo Hello from Wine ARM64!"), false));
        btnWinecfg.setOnClickListener(v -> launchGui("winecfg.exe"));
        btnWinemine.setOnClickListener(v -> launchGui("winemine.exe"));
        btnRunCustom.setOnClickListener(v -> {
            String raw = commandInput.getText().toString().trim();
            if (!TextUtils.isEmpty(raw)) {
                executeWine(Arrays.asList(raw.split("\\s+")), false);
            }
        });
        btnKill.setOnClickListener(v -> {
            setBusy(true);
            executor.execute(() -> runner.killServer(new WineRunner.OutputListener() {
                @Override
                public void onLog(String line) { appendLog(line); }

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

    private void launchGui(String program) {
        setBusy(true);
        String dbg = debugCheck.isChecked() ? "+err,+warn" : "-all";
        executor.execute(() -> {
            WineRunner.OutputListener listener = new WineRunner.OutputListener() {
                @Override
                public void onLog(String line) { appendLog(line); }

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
        });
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
        btnRunCustom.setEnabled(!busy);
        btnKill.setEnabled(!busy);
        btnReset.setEnabled(!busy);
    }

    private Button makeButton(String text) {
        Button b = new Button(this);
        b.setText(text);
        b.setAllCaps(false);
        return b;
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
