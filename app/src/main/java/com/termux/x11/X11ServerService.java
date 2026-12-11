package com.termux.x11;

import android.app.Service;
import android.content.Intent;
import android.os.IBinder;
import android.system.ErrnoException;
import android.system.Os;
import android.util.Log;

import java.io.File;

/**
 * Hosts the native libXlorie X11 server inside the isolated :x11 process.
 */
public class X11ServerService extends Service {
    private static final String TAG = "PocketPcX11";
    public static final String EXTRA_TMPDIR = "tmpdir";
    public static final String EXTRA_XKB_DIR = "xkb_dir";

    private boolean started = false;

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        if (started) {
            return START_NOT_STICKY;
        }
        String tmpDir = intent != null ? intent.getStringExtra(EXTRA_TMPDIR) : null;
        String xkbDir = intent != null ? intent.getStringExtra(EXTRA_XKB_DIR) : null;
        if (tmpDir == null || xkbDir == null) {
            Log.e(TAG, "Missing tmpdir or xkb_dir extras");
            stopSelf();
            return START_NOT_STICKY;
        }

        File x11UnixDir = new File(tmpDir, ".X11-unix");
        if (!x11UnixDir.isDirectory()) {
            x11UnixDir.mkdirs();
        }
        // Clear stale socket from a previous run if any
        new File(x11UnixDir, "X0").delete();

        try {
            Os.setenv("TMPDIR", tmpDir, true);
            Os.setenv("XKB_CONFIG_ROOT", xkbDir, true);
        } catch (ErrnoException e) {
            Log.e(TAG, "Failed to set X11 env vars", e);
            stopSelf();
            return START_NOT_STICKY;
        }

        try {
            System.loadLibrary("Xlorie");
        } catch (Throwable t) {
            Log.e(TAG, "Failed to load libXlorie.so", t);
            stopSelf();
            return START_NOT_STICKY;
        }

        CmdEntryPoint.ctx = getApplicationContext();
        started = true;
        Log.i(TAG, "Starting Xlorie on :0 (TMPDIR=" + tmpDir + ")");
        CmdEntryPoint.handler.post(() -> new CmdEntryPoint(new String[]{":0", "-ac"}));
        return START_NOT_STICKY;
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }
}
