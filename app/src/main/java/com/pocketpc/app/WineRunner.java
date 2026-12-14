package com.pocketpc.app;

import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.net.LocalSocket;
import android.net.LocalSocketAddress;
import android.os.Environment;
import android.system.ErrnoException;
import android.system.Os;

import com.termux.x11.X11ServerService;

import java.io.BufferedInputStream;
import java.io.EOFException;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.zip.GZIPInputStream;

/**
 * Extracts the bundled ARM64 Bionic Wine runtime and executes Wine commands.
 */
public final class WineRunner {

    public interface OutputListener {
        void onLog(String line);
        void onFinished(int exitCode);
    }

    private static final String ASSET_TARBALL = "wine-arm64.tgz";
    private static final String MARKER_NAME = ".extracted_ts";

    private final Context appContext;
    private final File wineRoot;
    private final File prefixDir;
    private final File homeDir;
    private final File tmpDir;
    private volatile boolean gpuSaverEnabled = true;
    private volatile Process activeProcess;

    public WineRunner(Context context) {
        this.appContext = context.getApplicationContext();
        File filesDir = appContext.getFilesDir();
        this.wineRoot = new File(filesDir, "wine");
        this.prefixDir = new File(filesDir, "wineprefix");
        this.homeDir = new File(filesDir, "home");
        this.tmpDir = new File(filesDir, "tmp");
    }

    public boolean isExtracted() {
        File marker = new File(wineRoot, MARKER_NAME);
        if (!marker.exists() || !getWineBinary().canExecute()) {
            return false;
        }
        String expected = String.valueOf(getApkUpdateTime());
        return expected.equals(readSmallFile(marker));
    }

    public File getWineBinary() {
        return new File(wineRoot, "arm64-v8a/bin/wine");
    }

    public File getTmpDir() {
        return tmpDir;
    }

    public void setGpuSaverEnabled(boolean enabled) {
        this.gpuSaverEnabled = enabled;
    }

    /**
     * Configures Termux:X11 display resolution, landscape orientation, fullscreen,
     * and GPU texture filtering so games render at phone-friendly internal resolutions
     * and upscale smoothly on display hardware.
     */
    public void applyDisplayProfile(String resolution, boolean stretch) {
        SharedPreferences prefs = appContext.getSharedPreferences(
                appContext.getPackageName() + "_preferences", Context.MODE_PRIVATE);
        SharedPreferences.Editor ed = prefs.edit();
        boolean isNative = (resolution == null || resolution.isEmpty() || "native".equals(resolution));
        if (isNative) {
            ed.putString("displayResolutionMode", "native");
            ed.putString("forceOrientation", "auto");
            ed.putBoolean("fullscreen", false);
            ed.putBoolean("hideCutout", false);
            ed.putBoolean("adjustResolution", false);
            ed.putBoolean("displayStretch", false);
            ed.putBoolean("showAdditionalKbd", true);
        } else {
            ed.putString("displayResolutionMode", "custom");
            ed.putString("displayResolutionCustom", resolution);
            ed.putString("forceOrientation", "landscape");
            ed.putBoolean("fullscreen", true);
            ed.putBoolean("hideCutout", true);
            ed.putBoolean("adjustResolution", false);
            ed.putBoolean("displayStretch", stretch);
            ed.putString("displayFilteringMode", "bilinear");
            ed.putBoolean("showAdditionalKbd", false);
        }
        ed.commit();
    }

    private File writeDxvkPerformanceConfig() {
        File conf = new File(tmpDir, "pocketpc_dxvk.conf");
        if (!gpuSaverEnabled) {
            if (conf.exists()) {
                conf.delete();
            }
            return null;
        }
        String content = ""
                + "d3d11.disableMsaa = True\n"
                + "d3d11.samplerAnisotropy = 1\n"
                + "d3d11.samplerLodBias = 0.5\n"
                + "d3d11.maxTessFactor = 8\n"
                + "dxgi.tearFree = False\n";
        try (FileOutputStream fos = new FileOutputStream(conf)) {
            fos.write(content.getBytes(StandardCharsets.UTF_8));
            return conf;
        } catch (IOException ignored) {
            return null;
        }
    }

    public File getXkbDir() {
        return new File(wineRoot, "share/X11/xkb");
    }

    public File getX11SocketFile() {
        return new File(tmpDir, ".X11-unix/X0");
    }

    public boolean ensureX11Started(OutputListener listener) {
        try {
            ensureExtracted(listener);
        } catch (Exception e) {
            listener.onLog("ERROR extracting Wine/XKB: " + e.getMessage());
            return false;
        }
        ensureDir(tmpDir);
        File xkbDir = getXkbDir();
        if (!xkbDir.isDirectory()) {
            listener.onLog("ERROR: XKB directory missing: " + xkbDir.getAbsolutePath());
            return false;
        }

        File sock = getX11SocketFile();
        if (isX11SocketReachable(sock)) {
            return true;
        }
        if (sock.exists()) {
            sock.delete();
        }

        listener.onLog("Starting embedded X11 server (Xlorie)...");
        Intent svc = new Intent(appContext, X11ServerService.class);
        svc.putExtra(X11ServerService.EXTRA_TMPDIR, tmpDir.getAbsolutePath());
        svc.putExtra(X11ServerService.EXTRA_XKB_DIR, xkbDir.getAbsolutePath());
        appContext.startService(svc);

        for (int i = 0; i < 50; i++) {
            if (isX11SocketReachable(sock)) {
                listener.onLog("X11 socket ready: " + sock.getAbsolutePath());
                return true;
            }
            try {
                Thread.sleep(100);
            } catch (InterruptedException e) {
                return false;
            }
        }
        listener.onLog("ERROR: Timed out waiting for X11 socket: " + sock.getAbsolutePath());
        return false;
    }

    private static boolean isX11SocketReachable(File sock) {
        if (!sock.exists()) {
            return false;
        }
        try (LocalSocket client = new LocalSocket()) {
            client.connect(new LocalSocketAddress(
                    sock.getAbsolutePath(), LocalSocketAddress.Namespace.FILESYSTEM));
            return true;
        } catch (IOException e) {
            return false;
        }
    }

    public synchronized void ensureExtracted(OutputListener listener) throws IOException {
        if (isExtracted()) {
            return;
        }
        listener.onLog("Extracting Wine ARM64 runtime...");
        deleteRecursive(wineRoot);
        if (!wineRoot.mkdirs() && !wineRoot.isDirectory()) {
            throw new IOException("Failed to create " + wineRoot);
        }

        try (InputStream raw = new BufferedInputStream(appContext.getAssets().open(ASSET_TARBALL), 65536);
             GZIPInputStream gz = new GZIPInputStream(raw, 65536)) {
            extractTar(gz, wineRoot, listener);
        } catch (IOException | RuntimeException e) {
            deleteRecursive(wineRoot);
            throw e;
        }

        File marker = new File(wineRoot, MARKER_NAME);
        try (FileOutputStream fos = new FileOutputStream(marker)) {
            fos.write(String.valueOf(getApkUpdateTime()).getBytes(StandardCharsets.UTF_8));
        }
        listener.onLog("Wine extracted to: " + wineRoot.getAbsolutePath());
    }

    public void runWine(List<String> args, String wineDebug, boolean withX11, OutputListener listener) {
        runWine(args, null, wineDebug, withX11, listener);
    }

    public void runWine(List<String> args, File workingDir, String wineDebug, boolean withX11, OutputListener listener) {
        if (withX11) {
            if (!ensureX11Started(listener)) {
                listener.onFinished(-1);
                return;
            }
        } else {
            try {
                ensureExtracted(listener);
            } catch (Exception e) {
                listener.onLog("ERROR extracting Wine: " + e.getMessage());
                listener.onFinished(-1);
                return;
            }
        }

        ensureDir(prefixDir);
        ensureDir(homeDir);
        ensureDir(tmpDir);
        ensureExternalDriveMapped();
        installDxvkIntoPrefix(listener);

        File binDir = new File(wineRoot, "arm64-v8a/bin");
        File wineBin = new File(binDir, "wine");
        File wineServer = new File(binDir, "wineserver");
        File libDir = new File(wineRoot, "arm64-v8a/lib");
        File unixDir = new File(libDir, "wine/aarch64-unix");
        File peDir = new File(libDir, "wine/aarch64-windows");
        File i386Dir = new File(libDir, "wine/i386-windows");

        List<String> command = new ArrayList<>();
        command.add(wineBin.getAbsolutePath());
        command.addAll(args);

        listener.onLog("$ " + joinArgs(command));

        File outLog = new File(tmpDir, "cmd_output_" + System.currentTimeMillis() + ".log");
        ProcessBuilder pb = new ProcessBuilder(command);
        File effectiveDir = (workingDir != null && workingDir.isDirectory()) ? workingDir : homeDir;
        pb.directory(effectiveDir);
        pb.redirectErrorStream(true);
        pb.redirectOutput(outLog);

        Map<String, String> env = pb.environment();
        env.put("HOME", homeDir.getAbsolutePath());
        env.put("TMPDIR", tmpDir.getAbsolutePath());
        env.put("XDG_RUNTIME_DIR", tmpDir.getAbsolutePath());
        env.put("WINEPREFIX", prefixDir.getAbsolutePath());
        env.put("WINESERVER", wineServer.getAbsolutePath());
        env.put("WINEDLLPATH", peDir.getAbsolutePath() + ":" + i386Dir.getAbsolutePath() + ":" + unixDir.getAbsolutePath());
        env.put("LD_LIBRARY_PATH", unixDir.getAbsolutePath() + ":" + libDir.getAbsolutePath());
        env.put("PATH", binDir.getAbsolutePath() + ":/system/bin:/vendor/bin");
        env.put("LC_ALL", "en_US.UTF-8");
        env.put("LANG", "en_US.UTF-8");
        env.put("WINEDEBUG", (wineDebug == null || wineDebug.isEmpty()) ? "-all" : wineDebug);
        env.put("DISPLAY", getX11SocketFile().getAbsolutePath());
        env.put("WINEDLLOVERRIDES", "d3d11,dxgi,d3d10core,d3d9,d3d8=n,b");
        env.put("DXVK_HUD", "devinfo,fps");
        File dxvkConf = writeDxvkPerformanceConfig();
        if (dxvkConf != null) {
            env.put("DXVK_CONFIG_FILE", dxvkConf.getAbsolutePath());
        } else {
            env.remove("DXVK_CONFIG_FILE");
        }

        try {
            Process proc = pb.start();
            activeProcess = proc;
            final boolean[] done = {false};
            Thread tailThread = new Thread(() -> tailLogFile(outLog, done, listener));
            tailThread.start();

            int code = proc.waitFor();
            done[0] = true;
            tailThread.join(1000);
            outLog.delete();
            ensureExternalDriveMapped();
            listener.onFinished(code);
        } catch (Exception e) {
            outLog.delete();
            listener.onLog("ERROR running Wine: " + e.getClass().getSimpleName() + ": " + e.getMessage());
            listener.onFinished(-1);
        } finally {
            activeProcess = null;
        }
    }

    private void ensureExternalDriveMapped() {
        File extRoot = Environment.getExternalStorageDirectory();
        if (extRoot == null) {
            return;
        }
        File dosDevices = new File(prefixDir, "dosdevices");
        if (!dosDevices.isDirectory()) {
            return;
        }
        File driveD = new File(dosDevices, "d:");
        String target = extRoot.getAbsolutePath();
        try {
            Os.lstat(driveD.getAbsolutePath());
            return;
        } catch (ErrnoException ignored) {
        }
        try {
            Os.symlink(target, driveD.getAbsolutePath());
        } catch (ErrnoException ignored) {
        }
    }

    public String toWinePath(File hostFile) {
        if (hostFile == null) {
            return "";
        }
        ensureExternalDriveMapped();
        File driveD = new File(prefixDir, "dosdevices/d:");
        String abs = hostFile.getAbsolutePath();
        File extRoot = Environment.getExternalStorageDirectory();
        if (extRoot != null) {
            try {
                Os.lstat(driveD.getAbsolutePath());
                String extPath = extRoot.getAbsolutePath();
                if (abs.equals(extPath)) {
                    return "D:\\";
                }
                if (abs.startsWith(extPath + "/")) {
                    return "D:\\" + abs.substring(extPath.length() + 1).replace('/', '\\');
                }
            } catch (ErrnoException ignored) {
            }
        }
        return abs;
    }

    private void installDxvkIntoPrefix(OutputListener listener) {
        File dxvkX64 = new File(wineRoot, "share/dxvk/x64");
        File dxvkX32 = new File(wineRoot, "share/dxvk/x32");
        if (!dxvkX64.isDirectory() && !dxvkX32.isDirectory()) {
            return;
        }
        String expected = readSmallFile(new File(wineRoot, MARKER_NAME));
        File marker = new File(prefixDir, ".dxvk_ts");
        if (marker.exists() && expected.equals(readSmallFile(marker))) {
            return;
        }
        try {
            File sys32 = new File(prefixDir, "drive_c/windows/system32");
            File syswow = new File(prefixDir, "drive_c/windows/syswow64");
            copyDllDir(dxvkX64, sys32);
            copyDllDir(dxvkX32, syswow);
            try (FileOutputStream fos = new FileOutputStream(marker)) {
                fos.write(expected.getBytes(StandardCharsets.UTF_8));
            }
            listener.onLog("Installed DXVK DLLs into wineprefix.");
        } catch (IOException e) {
            listener.onLog("WARNING: failed to install DXVK DLLs: " + e.getMessage());
        }
    }

    private static void copyDllDir(File srcDir, File dstDir) throws IOException {
        if (!srcDir.isDirectory()) {
            return;
        }
        ensureDir(dstDir);
        File[] files = srcDir.listFiles();
        if (files == null) {
            return;
        }
        byte[] buf = new byte[16384];
        for (File src : files) {
            if (!src.isFile()) {
                continue;
            }
            File dst = new File(dstDir, src.getName());
            try (FileInputStream in = new FileInputStream(src);
                 FileOutputStream out = new FileOutputStream(dst)) {
                int n;
                while ((n = in.read(buf)) > 0) {
                    out.write(buf, 0, n);
                }
            }
        }
    }

    public void killServer(OutputListener listener) {
        Process running = activeProcess;
        if (running != null) {
            running.destroyForcibly();
        }
        File wineServer = new File(wineRoot, "arm64-v8a/bin/wineserver");
        if (!wineServer.canExecute()) {
            listener.onLog("wineserver not extracted yet.");
            listener.onFinished(0);
            return;
        }
        try {
            ProcessBuilder pb = new ProcessBuilder(wineServer.getAbsolutePath(), "-k");
            pb.environment().put("WINEPREFIX", prefixDir.getAbsolutePath());
            pb.environment().put("TMPDIR", tmpDir.getAbsolutePath());
            pb.redirectErrorStream(true);
            Process p = pb.start();
            int code = p.waitFor();
            listener.onLog("wineserver -k finished.");
            listener.onFinished(code);
        } catch (Exception e) {
            listener.onLog("ERROR killing wineserver: " + e.getMessage());
            listener.onFinished(-1);
        }
    }

    private static void tailLogFile(File logFile, boolean[] done, OutputListener listener) {
        long offset = 0;
        StringBuilder partial = new StringBuilder();
        byte[] buf = new byte[4096];
        while (true) {
            boolean readAny = false;
            if (logFile.exists() && logFile.length() > offset) {
                try (FileInputStream fis = new FileInputStream(logFile)) {
                    long skipped = 0;
                    while (skipped < offset) {
                        long s = fis.skip(offset - skipped);
                        if (s <= 0) break;
                        skipped += s;
                    }
                    int n;
                    while ((n = fis.read(buf)) > 0) {
                        readAny = true;
                        offset += n;
                        partial.append(new String(buf, 0, n, StandardCharsets.UTF_8));
                        int nl;
                        while ((nl = partial.indexOf("\n")) >= 0) {
                            String line = partial.substring(0, nl);
                            if (line.endsWith("\r")) {
                                line = line.substring(0, line.length() - 1);
                            }
                            listener.onLog(line);
                            partial.delete(0, nl + 1);
                        }
                    }
                } catch (IOException ignored) {
                }
            }
            if (done[0] && !readAny) {
                if (partial.length() > 0) {
                    listener.onLog(partial.toString());
                }
                break;
            }
            try {
                Thread.sleep(40);
            } catch (InterruptedException e) {
                break;
            }
        }
    }

    public void resetPrefix() {
        File wineServer = new File(wineRoot, "arm64-v8a/bin/wineserver");
        if (wineServer.canExecute()) {
            try {
                ProcessBuilder pb = new ProcessBuilder(wineServer.getAbsolutePath(), "-k");
                pb.environment().put("WINEPREFIX", prefixDir.getAbsolutePath());
                pb.environment().put("TMPDIR", tmpDir.getAbsolutePath());
                pb.start().waitFor();
            } catch (Exception ignored) {
            }
        }
        deleteRecursive(prefixDir);
        File[] tmpChildren = tmpDir.listFiles();
        if (tmpChildren != null) {
            for (File child : tmpChildren) {
                if (!".X11-unix".equals(child.getName())) {
                    deleteRecursive(child);
                }
            }
        }
    }

    private static void extractTar(InputStream in, File destRoot, OutputListener listener) throws IOException {
        byte[] header = new byte[512];
        byte[] buf = new byte[65536];
        int fileCount = 0;

        while (true) {
            int n = readUpTo(in, header, 512);
            if (n == 0 || isZeroBlock(header)) {
                break;
            }
            if (n < 512) {
                throw new EOFException("Truncated tar header");
            }

            String name = parseTarString(header, 0, 100);
            String prefix = parseTarString(header, 345, 155);
            String fullName = prefix.isEmpty() ? name : (prefix + "/" + name);
            fullName = sanitizeRelativePath(fullName);

            int mode = (int) parseOctal(header, 100, 8);
            long size = parseOctal(header, 124, 12);
            byte typeFlag = header[156];
            String linkName = parseTarString(header, 157, 100);

            if (fullName.isEmpty()) {
                skipTarPayload(in, size);
                continue;
            }

            File outFile = new File(destRoot, fullName);
            String canonicalDest = destRoot.getCanonicalPath();
            if (!outFile.getCanonicalPath().startsWith(canonicalDest + File.separator)
                    && !outFile.getCanonicalPath().equals(canonicalDest)) {
                throw new IOException("Blocked unsafe tar path: " + fullName);
            }

            if (typeFlag == '5') {
                ensureDir(outFile);
                chmodSafe(outFile, mode);
            } else if (typeFlag == '2') {
                ensureParent(outFile);
                outFile.delete();
                try {
                    Os.symlink(linkName, outFile.getAbsolutePath());
                } catch (ErrnoException e) {
                    throw new IOException("symlink failed for " + fullName + ": " + e.getMessage(), e);
                }
            } else if (typeFlag == '0' || typeFlag == 0) {
                ensureParent(outFile);
                try (FileOutputStream fos = new FileOutputStream(outFile)) {
                    long remaining = size;
                    while (remaining > 0) {
                        int chunk = (int) Math.min(buf.length, remaining);
                        int read = readUpTo(in, buf, chunk);
                        if (read <= 0) {
                            throw new EOFException("Unexpected EOF inside " + fullName);
                        }
                        fos.write(buf, 0, read);
                        remaining -= read;
                    }
                }
                long pad = (512 - (size % 512)) % 512;
                skipFully(in, pad);
                chmodSafe(outFile, mode);
                fileCount++;
                if (fileCount % 250 == 0) {
                    listener.onLog("Extracted " + fileCount + " files...");
                }
            } else {
                skipTarPayload(in, size);
            }
        }
        listener.onLog("Extracted " + fileCount + " files total.");
    }

    private static void skipTarPayload(InputStream in, long size) throws IOException {
        long pad = (512 - (size % 512)) % 512;
        skipFully(in, size + pad);
    }

    private static void skipFully(InputStream in, long bytes) throws IOException {
        byte[] scratch = new byte[4096];
        long remaining = bytes;
        while (remaining > 0) {
            int n = in.read(scratch, 0, (int) Math.min(scratch.length, remaining));
            if (n < 0) {
                throw new EOFException("Unexpected EOF while skipping");
            }
            remaining -= n;
        }
    }

    private static int readUpTo(InputStream in, byte[] dst, int len) throws IOException {
        int total = 0;
        while (total < len) {
            int n = in.read(dst, total, len - total);
            if (n < 0) {
                return total;
            }
            total += n;
        }
        return total;
    }

    private static boolean isZeroBlock(byte[] block) {
        for (byte b : block) {
            if (b != 0) return false;
        }
        return true;
    }

    private static String parseTarString(byte[] buf, int offset, int length) {
        int end = offset;
        int limit = offset + length;
        while (end < limit && buf[end] != 0) {
            end++;
        }
        return new String(buf, offset, end - offset, StandardCharsets.UTF_8);
    }

    private static long parseOctal(byte[] buf, int offset, int length) {
        long val = 0;
        int limit = offset + length;
        for (int i = offset; i < limit; i++) {
            byte b = buf[i];
            if (b == 0 || b == ' ') {
                if (val > 0) break;
                continue;
            }
            if (b >= '0' && b <= '7') {
                val = (val << 3) + (b - '0');
            }
        }
        return val;
    }

    private static String sanitizeRelativePath(String path) {
        String p = path;
        while (p.startsWith("./")) p = p.substring(2);
        while (p.startsWith("/")) p = p.substring(1);
        while (p.endsWith("/")) p = p.substring(0, p.length() - 1);
        return p.equals(".") ? "" : p;
    }

    private static void ensureParent(File f) throws IOException {
        File parent = f.getParentFile();
        if (parent != null) {
            ensureDir(parent);
        }
    }

    private static void ensureDir(File d) {
        if (!d.isDirectory()) {
            d.mkdirs();
        }
    }

    private static void chmodSafe(File f, int mode) {
        if (mode <= 0) return;
        try {
            Os.chmod(f.getAbsolutePath(), mode & 0777);
        } catch (ErrnoException ignored) {
        }
    }

    private static void deleteRecursive(File target) {
        if (target == null) {
            return;
        }
        try {
            int mode = Os.lstat(target.getAbsolutePath()).st_mode;
            boolean isDir = (mode & 0170000) == 0040000;
            if (!isDir) {
                target.delete();
                return;
            }
        } catch (ErrnoException e) {
            return;
        }
        File[] children = target.listFiles();
        if (children != null) {
            for (File child : children) {
                deleteRecursive(child);
            }
        }
        target.delete();
    }

    private long getApkUpdateTime() {
        try {
            return appContext.getPackageManager()
                    .getPackageInfo(appContext.getPackageName(), 0).lastUpdateTime;
        } catch (PackageManager.NameNotFoundException e) {
            return 0L;
        }
    }

    private static String readSmallFile(File f) {
        try (FileInputStream fis = new FileInputStream(f)) {
            byte[] data = new byte[64];
            int n = fis.read(data);
            return n > 0 ? new String(data, 0, n, StandardCharsets.UTF_8).trim() : "";
        } catch (IOException e) {
            return "";
        }
    }

    private static String joinArgs(List<String> args) {
        StringBuilder sb = new StringBuilder();
        for (int i = 0; i < args.size(); i++) {
            if (i > 0) sb.append(' ');
            sb.append(args.get(i));
        }
        return sb.toString();
    }
}
