package com.sampmobile.launcher.update;

import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.net.Uri;
import android.os.Build;
import android.provider.Settings;
import android.util.Log;
import android.view.ViewGroup;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;
import android.widget.Toast;

import androidx.appcompat.app.AlertDialog;
import androidx.appcompat.app.AppCompatActivity;
import androidx.core.content.FileProvider;

import com.sampmobile.launcher.BuildConfig;
import com.sampmobile.launcher.utils.I18n;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.RandomAccessFile;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.List;
import java.util.Locale;
import java.util.concurrent.atomic.AtomicBoolean;

/**
 * Self-contained APK update checker, resumable downloader, SHA-256 verifier,
 * and Android package-installer bridge.
 *
 * Designed to be pre-wired before {@code update.open-mp.cn} goes live:
 * silent startup checks fail fast with short timeouts and zero UI interruption
 * while the host is unconfigured, and activate automatically once {@code latest.json}
 * is published.
 */
public final class AppUpdateManager {

    private static final String TAG = "AppUpdateManager";
    private static final String PREFS_NAME = "app_update_prefs";
    private static final String KEY_IGNORED_VERSION = "ignored_version_code";

    private static final int MANIFEST_CONNECT_TIMEOUT_MS = 4000;
    private static final int MANIFEST_READ_TIMEOUT_MS = 5000;
    private static final int DOWNLOAD_CONNECT_TIMEOUT_MS = 12000;
    private static final int DOWNLOAD_READ_TIMEOUT_MS = 25000;
    private static final int MAX_MANIFEST_BYTES = 128 * 1024;
    private static final int MAX_REDIRECTS = 5;

    private static final AtomicBoolean sSilentCheckedThisProcess = new AtomicBoolean(false);
    private static final AtomicBoolean sCheckRunning = new AtomicBoolean(false);
    private static final AtomicBoolean sDownloadRunning = new AtomicBoolean(false);

    private AppUpdateManager() {}

    /**
     * Performs a silent background update check once per launcher process.
     * Errors (including DNS NXDOMAIN before open-mp.cn is deployed) are ignored quietly.
     */
    public static void checkSilently(AppCompatActivity activity) {
        if (activity == null || activity.isFinishing() || activity.isDestroyed()) return;
        if (!sSilentCheckedThisProcess.compareAndSet(false, true)) return;
        runCheck(activity, true, null);
    }

    /**
     * Performs a user-initiated check (from Settings → About), always reporting outcome.
     */
    public static void checkManually(AppCompatActivity activity, Runnable onFinished) {
        if (activity == null || activity.isFinishing() || activity.isDestroyed()) {
            if (onFinished != null) onFinished.run();
            return;
        }
        runCheck(activity, false, onFinished);
    }

    private static void runCheck(AppCompatActivity activity, boolean silent, Runnable onFinished) {
        if (!sCheckRunning.compareAndSet(false, true)) {
            if (!silent) {
                Toast.makeText(activity, I18n.tr("正在检查更新，请稍候..."), Toast.LENGTH_SHORT).show();
            }
            if (onFinished != null) onFinished.run();
            return;
        }

        final Context appCtx = activity.getApplicationContext();
        Thread t = new Thread(() -> {
            AppUpdateManifest manifest = null;
            String lastError = null;
            try {
                List<String> urls = AppUpdateManifest.resolveManifestUrls(
                        BuildConfig.APP_UPDATE_MANIFEST_URL, BuildConfig.DEBUG);
                for (String url : urls) {
                    try {
                        String body = fetchManifestString(url);
                        manifest = AppUpdateManifest.parse(body, BuildConfig.DEBUG);
                        break;
                    } catch (Exception e) {
                        lastError = e.getMessage();
                        Log.d(TAG, "Manifest probe skipped (" + url + "): " + lastError);
                    }
                }
            } finally {
                sCheckRunning.set(false);
            }

            final AppUpdateManifest result = manifest;
            final String errMsg = lastError;
            activity.runOnUiThread(() -> {
                if (onFinished != null) {
                    onFinished.run();
                }
                if (activity.isFinishing() || activity.isDestroyed()) {
                    return;
                }
                if (result == null) {
                    if (!silent) {
                        Toast.makeText(activity,
                                I18n.tr("暂未检测到更新服务（open-mp.cn 尚未上线或网络异常）"),
                                Toast.LENGTH_LONG).show();
                        Log.i(TAG, "Manual update check unavailable: " + errMsg);
                    }
                    return;
                }

                int currentCode = BuildConfig.VERSION_CODE;
                if (!result.isUpdateAvailable(currentCode)) {
                    cleanupOldUpdateApks(appCtx, -1);
                    if (!silent) {
                        Toast.makeText(activity,
                                String.format(Locale.US, I18n.tr("当前已是最新版本 (v%s)"), BuildConfig.VERSION_NAME),
                                Toast.LENGTH_SHORT).show();
                    }
                    return;
                }

                boolean mandatory = result.isMandatory(currentCode);
                if (silent && !mandatory) {
                    int ignored = getPrefs(appCtx).getInt(KEY_IGNORED_VERSION, 0);
                    if (ignored == result.versionCode) {
                        return;
                    }
                }

                showUpdateAvailableDialog(activity, result, mandatory);
            });
        }, "AppUpdateCheck");
        t.setDaemon(true);
        t.start();
    }

    private static void showUpdateAvailableDialog(AppCompatActivity activity,
            AppUpdateManifest manifest, boolean mandatory) {
        StringBuilder msg = new StringBuilder();
        msg.append(String.format(Locale.US,
                I18n.tr("当前版本：v%s\n最新版本：v%s"),
                BuildConfig.VERSION_NAME, manifest.versionName));
        if (manifest.sizeBytes > 0) {
            msg.append(String.format(Locale.US, I18n.tr("\n安装包大小：%s"), formatBytes(manifest.sizeBytes)));
        }
        String notes = manifest.localizedChangelog(I18n.isEnglish());
        if (!notes.isEmpty()) {
            msg.append(I18n.tr("\n\n更新内容：\n")).append(notes);
        }
        msg.append(I18n.tr("\n\n覆盖安装将完整保留您的游戏数据包、模组与个人设置。"));

        AlertDialog.Builder builder = new AlertDialog.Builder(activity)
                .setTitle(mandatory ? I18n.tr("发现重要更新") : I18n.tr("发现新版本"))
                .setMessage(msg.toString())
                .setCancelable(!mandatory);

        if (manifest.hasDirectDownload()) {
            builder.setPositiveButton(I18n.tr("立即更新"), (d, w) ->
                    startDownloadAndInstall(activity, manifest, mandatory));
        } else {
            builder.setPositiveButton(I18n.tr("前往下载"), (d, w) ->
                    openInBrowser(activity, manifest.releasePageUrl));
        }

        if (mandatory) {
            builder.setNegativeButton(I18n.tr("浏览器下载"), (d, w) ->
                    openInBrowser(activity, manifest.releasePageUrl));
        } else {
            builder.setNegativeButton(I18n.tr("稍后"), null);
            builder.setNeutralButton(I18n.tr("忽略此版本"), (d, w) ->
                    getPrefs(activity).edit().putInt(KEY_IGNORED_VERSION, manifest.versionCode).apply());
        }

        builder.show();
    }

    private static void startDownloadAndInstall(AppCompatActivity activity,
            AppUpdateManifest manifest, boolean mandatory) {
        if (activity == null || activity.isFinishing() || activity.isDestroyed()) return;
        if (!AppUpdateManifest.isValidSha256Hex(manifest.sha256)) {
            openInBrowser(activity, manifest.releasePageUrl);
            return;
        }
        if (!sDownloadRunning.compareAndSet(false, true)) {
            Toast.makeText(activity, I18n.tr("正在下载更新包，请稍候..."), Toast.LENGTH_SHORT).show();
            return;
        }
        final AtomicBoolean cancelled = new AtomicBoolean(false);

        int pad = dp(activity, 20);
        LinearLayout container = new LinearLayout(activity);
        container.setOrientation(LinearLayout.VERTICAL);
        container.setPadding(pad, dp(activity, 14), pad, dp(activity, 8));

        TextView tvStatus = new TextView(activity);
        tvStatus.setText(I18n.tr("正在连接更新服务器..."));
        container.addView(tvStatus);

        ProgressBar progressBar = new ProgressBar(activity, null, android.R.attr.progressBarStyleHorizontal);
        progressBar.setIndeterminate(true);
        progressBar.setMax(1000);
        LinearLayout.LayoutParams pbLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        pbLp.topMargin = dp(activity, 10);
        container.addView(progressBar, pbLp);

        TextView tvBytes = new TextView(activity);
        tvBytes.setText("");
        LinearLayout.LayoutParams bytesLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        bytesLp.topMargin = dp(activity, 6);
        container.addView(tvBytes, bytesLp);

        AlertDialog progressDialog = new AlertDialog.Builder(activity)
                .setTitle(String.format(Locale.US, I18n.tr("正在下载 v%s"), manifest.versionName))
                .setView(container)
                .setCancelable(false)
                .setNegativeButton(I18n.tr("取消"), (d, w) -> cancelled.set(true))
                .setNeutralButton(I18n.tr("浏览器下载"), (d, w) -> {
                    cancelled.set(true);
                    openInBrowser(activity, manifest.hasDirectDownload()
                            ? manifest.allDownloadUrls().get(0) : manifest.releasePageUrl);
                })
                .create();
        progressDialog.show();

        final Context appCtx = activity.getApplicationContext();
        Thread worker = new Thread(() -> {
            File targetApk = null;
            String error = null;
            try {
                File dir = ensureUpdateDir(appCtx);
                cleanupOldUpdateApks(appCtx, manifest.versionCode);
                File finalFile = new File(dir, "samp-update-" + manifest.versionCode + ".apk");
                File partFile = new File(dir, "samp-update-" + manifest.versionCode + ".apk.part");

                // Reuse already verified APK if user granted unknown-sources permission and returned.
                boolean alreadyReady = finalFile.isFile() && finalFile.length() > 0
                        && verifySha256(finalFile, manifest.sha256);
                if (!alreadyReady) {
                    if (finalFile.exists()) {
                        //noinspection ResultOfMethodCallIgnored
                        finalFile.delete();
                    }
                    List<String> urls = manifest.allDownloadUrls();
                    boolean verified = false;
                    for (int resumeAttempt = 0; resumeAttempt < 2 && !verified && !cancelled.get(); resumeAttempt++) {
                        boolean hadExistingPart = partFile.isFile() && partFile.length() > 0;
                        IOException lastIo = null;
                        boolean downloaded = false;
                        for (int i = 0; i < urls.size(); i++) {
                            if (cancelled.get()) break;
                            final String url = urls.get(i);
                            final int mirrorIdx = i + 1;
                            final int mirrorTotal = urls.size();
                            activity.runOnUiThread(() -> {
                                if (activity.isFinishing() || activity.isDestroyed()) return;
                                if (mirrorTotal > 1) {
                                    tvStatus.setText(String.format(Locale.US,
                                            I18n.tr("正在下载更新包（节点 %d/%d）..."), mirrorIdx, mirrorTotal));
                                } else {
                                    tvStatus.setText(I18n.tr("正在下载更新包..."));
                                }
                            });
                            try {
                                downloadToPart(url, partFile, manifest.sizeBytes, cancelled, (done, total) ->
                                        activity.runOnUiThread(() -> {
                                            if (activity.isFinishing() || activity.isDestroyed()) return;
                                            if (total > 0) {
                                                progressBar.setIndeterminate(false);
                                                int permille = (int) Math.min(1000L, (done * 1000L) / total);
                                                progressBar.setProgress(permille);
                                                tvBytes.setText(String.format(Locale.US, "%s / %s (%.1f%%)",
                                                        formatBytes(done), formatBytes(total), (done * 100.0) / total));
                                            } else {
                                                progressBar.setIndeterminate(true);
                                                tvBytes.setText(formatBytes(done));
                                            }
                                        }));
                                downloaded = !cancelled.get();
                                if (downloaded) break;
                            } catch (IOException e) {
                                lastIo = e;
                                Log.w(TAG, "Download mirror failed (" + url + "): " + e.getMessage());
                            }
                        }
                        if (cancelled.get()) {
                            return;
                        }
                        if (!downloaded) {
                            throw lastIo != null ? lastIo : new IOException(I18n.tr("下载失败"));
                        }

                        activity.runOnUiThread(() -> {
                            if (activity.isFinishing() || activity.isDestroyed()) return;
                            tvStatus.setText(I18n.tr("正在校验安装包完整性 (SHA-256)..."));
                            progressBar.setIndeterminate(true);
                        });
                        if (verifySha256(partFile, manifest.sha256)) {
                            verified = true;
                        } else {
                            //noinspection ResultOfMethodCallIgnored
                            partFile.delete();
                            if (!hadExistingPart || resumeAttempt == 1) {
                                throw new IOException(I18n.tr("安装包 SHA-256 校验不通过，已自动删除残包，请重试"));
                            }
                            Log.w(TAG, "Stale .part SHA-256 mismatch; retrying clean full download once");
                        }
                    }

                    if (!partFile.renameTo(finalFile)) {
                        throw new IOException(I18n.tr("无法保存下载完成的安装包"));
                    }
                }
                targetApk = finalFile;
            } catch (Exception e) {
                error = e.getMessage() != null ? e.getMessage() : e.toString();
                Log.e(TAG, "APK update failed", e);
            } finally {
                sDownloadRunning.set(false);
            }

            final File readyApk = targetApk;
            final String errStr = error;
            activity.runOnUiThread(() -> {
                if (activity.isFinishing() || activity.isDestroyed()) {
                    return;
                }
                if (progressDialog.isShowing()) {
                    try {
                        progressDialog.dismiss();
                    } catch (IllegalArgumentException ignored) {
                    }
                }
                if (cancelled.get()) {
                    return;
                }
                if (readyApk == null) {
                    new AlertDialog.Builder(activity)
                            .setTitle(I18n.tr("下载失败"))
                            .setMessage(errStr)
                            .setPositiveButton(I18n.tr("重试"), (d, w) ->
                                    startDownloadAndInstall(activity, manifest, mandatory))
                            .setNeutralButton(I18n.tr("浏览器下载"), (d, w) ->
                                    openInBrowser(activity, manifest.releasePageUrl))
                            .setNegativeButton(I18n.tr("关闭"), null)
                            .show();
                    return;
                }
                triggerApkInstall(activity, readyApk, manifest);
            });
        }, "AppUpdateDownload");
        worker.setDaemon(true);
        worker.start();
    }

    private static void triggerApkInstall(AppCompatActivity activity, File apkFile,
            AppUpdateManifest manifest) {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O
                && !activity.getPackageManager().canRequestPackageInstalls()) {
            new AlertDialog.Builder(activity)
                    .setTitle(I18n.tr("需要允许安装应用"))
                    .setMessage(I18n.tr("更新包已下载完成。请在系统设置中允许本应用安装未知来源应用，返回后点击「立即安装」即可原地覆盖更新。"))
                    .setPositiveButton(I18n.tr("去授权"), (d, w) -> {
                        try {
                            Intent permIntent = new Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES,
                                    Uri.parse("package:" + activity.getPackageName()));
                            activity.startActivity(permIntent);
                        } catch (Exception e) {
                            openInBrowser(activity, manifest.releasePageUrl);
                        }
                        showRetryInstallDialog(activity, apkFile, manifest);
                    })
                    .setNegativeButton(I18n.tr("取消"), null)
                    .show();
            return;
        }
        launchSystemPackageInstaller(activity, apkFile, manifest);
    }

    private static void showRetryInstallDialog(AppCompatActivity activity, File apkFile,
            AppUpdateManifest manifest) {
        new AlertDialog.Builder(activity)
                .setTitle(I18n.tr("更新包已就绪"))
                .setMessage(String.format(Locale.US,
                        I18n.tr("版本 v%s 已下载并校验通过，授权完成后点击下方按钮立即安装。"),
                        manifest.versionName))
                .setPositiveButton(I18n.tr("立即安装"), (d, w) ->
                        launchSystemPackageInstaller(activity, apkFile, manifest))
                .setNegativeButton(I18n.tr("稍后"), null)
                .show();
    }

    private static void launchSystemPackageInstaller(AppCompatActivity activity, File apkFile,
            AppUpdateManifest manifest) {
        try {
            Uri uri = FileProvider.getUriForFile(
                    activity, activity.getPackageName() + ".provider", apkFile);
            Intent intent = new Intent(Intent.ACTION_VIEW);
            intent.setDataAndType(uri, "application/vnd.android.package-archive");
            intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_ACTIVITY_NEW_TASK);
            activity.startActivity(intent);
        } catch (Exception e) {
            Log.e(TAG, "Failed to start package installer", e);
            Toast.makeText(activity, I18n.tr("无法调起系统安装器，请尝试使用浏览器下载安装"), Toast.LENGTH_LONG).show();
            openInBrowser(activity, manifest.releasePageUrl);
        }
    }

    private static void openInBrowser(Context ctx, String url) {
        if (!AppUpdateManifest.isValidUpdateUrl(url, BuildConfig.DEBUG)) return;
        try {
            Intent intent = new Intent(Intent.ACTION_VIEW, Uri.parse(url));
            intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
            ctx.startActivity(intent);
        } catch (Exception e) {
            Toast.makeText(ctx, I18n.tr("无法打开浏览器"), Toast.LENGTH_SHORT).show();
        }
    }

    // ------------------------------------------------------------------ Network & IO

    private interface ProgressCallback {
        void onProgress(long downloadedBytes, long totalBytes);
    }

    private static String fetchManifestString(String urlStr) throws IOException {
        HttpURLConnection conn = openWithRedirects(urlStr, MANIFEST_CONNECT_TIMEOUT_MS,
                MANIFEST_READ_TIMEOUT_MS, -1L);
        try {
            int code = conn.getResponseCode();
            if (code != HttpURLConnection.HTTP_OK) {
                throw new IOException("HTTP " + code);
            }
            try (InputStream in = conn.getInputStream();
                 ByteArrayOutputStream bos = new ByteArrayOutputStream()) {
                byte[] buf = new byte[4096];
                int n;
                int total = 0;
                while ((n = in.read(buf)) > 0) {
                    total += n;
                    if (total > MAX_MANIFEST_BYTES) {
                        throw new IOException("Manifest exceeds size cap");
                    }
                    bos.write(buf, 0, n);
                }
                return new String(bos.toByteArray(), StandardCharsets.UTF_8);
            }
        } finally {
            conn.disconnect();
        }
    }

    private static void downloadToPart(String urlStr, File partFile, long expectedSize,
            AtomicBoolean cancelled, ProgressCallback callback) throws IOException {
        long existing = partFile.isFile() ? partFile.length() : 0L;
        if (expectedSize > 0 && existing > expectedSize) {
            //noinspection ResultOfMethodCallIgnored
            partFile.delete();
            existing = 0L;
        }

        HttpURLConnection conn = openWithRedirects(urlStr, DOWNLOAD_CONNECT_TIMEOUT_MS,
                DOWNLOAD_READ_TIMEOUT_MS, existing > 0 ? existing : -1L);
        try {
            int code = conn.getResponseCode();
            boolean append;
            long totalBytes;
            if (code == HttpURLConnection.HTTP_PARTIAL && existing > 0) {
                append = true;
                long remaining = conn.getContentLengthLong();
                totalBytes = remaining > 0 ? (existing + remaining) : expectedSize;
            } else if (code == HttpURLConnection.HTTP_OK) {
                append = false;
                existing = 0L;
                long contentLen = conn.getContentLengthLong();
                totalBytes = contentLen > 0 ? contentLen : expectedSize;
            } else if (code == 416 && existing > 0) {
                // Range Not Satisfiable: file may already be complete or server file changed.
                //noinspection ResultOfMethodCallIgnored
                partFile.delete();
                throw new IOException("HTTP 416 (stale partial file cleared)");
            } else {
                throw new IOException("HTTP " + code);
            }

            try (InputStream in = conn.getInputStream();
                 RandomAccessFile raf = new RandomAccessFile(partFile, "rw")) {
                if (append) {
                    raf.seek(existing);
                } else {
                    raf.setLength(0L);
                }
                long done = existing;
                long lastEmitMs = 0L;
                byte[] buf = new byte[32 * 1024];
                int n;
                while ((n = in.read(buf)) > 0) {
                    if (cancelled.get()) {
                        return;
                    }
                    raf.write(buf, 0, n);
                    done += n;
                    long now = System.currentTimeMillis();
                    if (now - lastEmitMs >= 120L || (totalBytes > 0 && done >= totalBytes)) {
                        lastEmitMs = now;
                        callback.onProgress(done, totalBytes);
                    }
                }
                callback.onProgress(done, totalBytes);
            }
        } finally {
            conn.disconnect();
        }
    }

    private static HttpURLConnection openWithRedirects(String initialUrl, int connectMs,
            int readMs, long rangeStart) throws IOException {
        if (!AppUpdateManifest.isValidUpdateUrl(initialUrl, BuildConfig.DEBUG)) {
            throw new IOException("Blocked insecure update URL");
        }
        String current = initialUrl;
        for (int hop = 0; hop <= MAX_REDIRECTS; hop++) {
            HttpURLConnection conn = (HttpURLConnection) new URL(current).openConnection();
            conn.setInstanceFollowRedirects(false);
            conn.setConnectTimeout(connectMs);
            conn.setReadTimeout(readMs);
            conn.setRequestProperty("User-Agent", "SAMP-Mobile-Android/" + BuildConfig.VERSION_NAME);
            conn.setRequestProperty("Cache-Control", "no-cache");
            if (rangeStart > 0) {
                conn.setRequestProperty("Range", "bytes=" + rangeStart + "-");
            }
            int code = conn.getResponseCode();
            if (code == HttpURLConnection.HTTP_MOVED_PERM
                    || code == HttpURLConnection.HTTP_MOVED_TEMP
                    || code == HttpURLConnection.HTTP_SEE_OTHER
                    || code == 307 || code == 308) {
                String location = conn.getHeaderField("Location");
                conn.disconnect();
                if (location == null || location.isEmpty()) {
                    throw new IOException("Redirect without Location header");
                }
                current = new URL(new URL(current), location).toString();
                if (!AppUpdateManifest.isValidUpdateUrl(current, BuildConfig.DEBUG)) {
                    throw new IOException("Blocked non-HTTPS redirect downgrade");
                }
                continue;
            }
            return conn;
        }
        throw new IOException("Too many redirects");
    }

    private static File ensureUpdateDir(Context ctx) throws IOException {
        File dir = ctx.getExternalFilesDir("updates");
        if (dir == null) {
            dir = new File(ctx.getCacheDir(), "updates");
        }
        if (!dir.isDirectory() && !dir.mkdirs()) {
            throw new IOException("Cannot create updates directory: " + dir);
        }
        return dir;
    }

    private static void cleanupOldUpdateApks(Context ctx, int keepVersionCode) {
        File[] roots = new File[]{
                ctx.getExternalFilesDir("updates"),
                new File(ctx.getCacheDir(), "updates")
        };
        String keepPrefix = keepVersionCode > 0 ? ("samp-update-" + keepVersionCode + ".apk") : null;
        for (File dir : roots) {
            if (dir == null || !dir.isDirectory()) continue;
            File[] files = dir.listFiles();
            if (files == null) continue;
            for (File f : files) {
                String name = f.getName();
                if (keepPrefix != null && (name.equals(keepPrefix) || name.equals(keepPrefix + ".part"))) {
                    continue;
                }
                //noinspection ResultOfMethodCallIgnored
                f.delete();
            }
        }
    }

    private static boolean verifySha256(File file, String expectedHex) throws IOException {
        final MessageDigest md;
        try {
            md = MessageDigest.getInstance("SHA-256");
        } catch (NoSuchAlgorithmException e) {
            throw new IOException("SHA-256 unavailable", e);
        }
        try (InputStream in = new FileInputStream(file)) {
            byte[] buf = new byte[32 * 1024];
            int n;
            while ((n = in.read(buf)) > 0) {
                md.update(buf, 0, n);
            }
        }
        byte[] digest = md.digest();
        StringBuilder sb = new StringBuilder(64);
        for (byte b : digest) {
            sb.append(String.format(Locale.US, "%02x", b & 0xFF));
        }
        return sb.toString().equalsIgnoreCase(expectedHex);
    }

    private static SharedPreferences getPrefs(Context ctx) {
        return ctx.getApplicationContext().getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE);
    }

    private static String formatBytes(long bytes) {
        if (bytes >= 1024L * 1024L) {
            return String.format(Locale.US, "%.1f MB", bytes / (1024.0 * 1024.0));
        }
        if (bytes >= 1024L) {
            return String.format(Locale.US, "%.0f KB", bytes / 1024.0);
        }
        return bytes + " B";
    }

    private static int dp(Context ctx, int dp) {
        return Math.round(dp * ctx.getResources().getDisplayMetrics().density);
    }
}
