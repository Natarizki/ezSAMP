package com.sampmobile.launcher.update;

import org.junit.Test;

import java.util.List;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;
import static org.junit.Assert.fail;

public class AppUpdateManifestTest {

    @Test
    public void presetUrlsDefaultToEzSampRepo() {
        List<String> urls = AppUpdateManifest.resolveManifestUrls("");
        assertEquals(2, urls.size());
        assertEquals("https://raw.githubusercontent.com/Natarizki/ezSAMP/main/update/latest.json", urls.get(0));
        assertEquals("https://cdn.jsdelivr.net/gh/Natarizki/ezSAMP@main/update/latest.json", urls.get(1));

        List<String> overridden = AppUpdateManifest.resolveManifestUrls("https://test.example.com/latest.json");
        assertEquals(3, overridden.size());
        assertEquals("https://test.example.com/latest.json", overridden.get(0));
        assertEquals("https://raw.githubusercontent.com/Natarizki/ezSAMP/main/update/latest.json", overridden.get(1));
    }

    @Test
    public void parsesValidManifestAndEvaluatesVersionAndFallbacks() throws Exception {
        String sha = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
        String json = "{"
                + "\"schema\": 1,"
                + "\"versionCode\": 10012,"
                + "\"versionName\": \"1.0.0.111\","
                + "\"minVersionCode\": 10010,"
                + "\"apkUrl\": \"https://dl.open-mp.cn/android/samp-1.0.0.111.apk\","
                + "\"fallbackUrls\": [\"https://dl.open-mp.cn/android/samp-1.0.0.111.apk\", \"https://mirror.open-mp.cn/samp.apk\", \"ftp://bad.example/a.apk\"],"
                + "\"sha256\": \"" + sha + "\","
                + "\"sizeBytes\": 52428800,"
                + "\"changelogZh\": \"修复地面贴图 UV\","
                + "\"changelogEn\": \"Fixed ground texture UV\","
                + "\"releasePageUrl\": \"https://open-mp.cn/download\""
                + "}";

        AppUpdateManifest m = AppUpdateManifest.parse(json);
        assertEquals(1, m.schema);
        assertEquals(10012, m.versionCode);
        assertEquals("1.0.0.111", m.versionName);
        assertTrue(m.isUpdateAvailable(10009));
        assertFalse(m.isUpdateAvailable(10012));
        assertFalse(m.isUpdateAvailable(10013));
        assertTrue(m.isMandatory(10009));
        assertFalse(m.isMandatory(10010));
        assertEquals(sha, m.sha256);
        assertEquals(52428800L, m.sizeBytes);
        assertEquals("修复地面贴图 UV", m.localizedChangelog(false));
        assertEquals("Fixed ground texture UV", m.localizedChangelog(true));
        assertEquals("https://open-mp.cn/download", m.releasePageUrl);

        List<String> dl = m.allDownloadUrls();
        assertEquals(2, dl.size());
        assertEquals("https://dl.open-mp.cn/android/samp-1.0.0.111.apk", dl.get(0));
        assertEquals("https://mirror.open-mp.cn/samp.apk", dl.get(1));
    }

    @Test
    public void rejectsUnsupportedSchemaAndInvalidSha256() {
        try {
            AppUpdateManifest.parse("{\"schema\":2,\"versionCode\":10010,\"versionName\":\"1.0\"}");
            fail("Expected ParseException for schema=2");
        } catch (AppUpdateManifest.ParseException expected) {
            assertTrue(expected.getMessage().contains("schema"));
        }

        try {
            AppUpdateManifest.parse("{\"schema\":1,\"versionCode\":10010,\"versionName\":\"1.0\",\"sha256\":\"not-hex\"}");
            fail("Expected ParseException for bad sha256");
        } catch (AppUpdateManifest.ParseException expected) {
            assertTrue(expected.getMessage().contains("sha256"));
        }

        try {
            AppUpdateManifest.parse("{\"schema\":1,\"versionCode\":10010,\"versionName\":\"1.0\",\"apkUrl\":\"file:///sdcard/evil.apk\"}");
            fail("Expected ParseException for non-https apkUrl");
        } catch (AppUpdateManifest.ParseException expected) {
            assertTrue(expected.getMessage().contains("apkUrl"));
        }

        try {
            AppUpdateManifest.parse("{\"schema\":1,\"versionCode\":10010,\"versionName\":\"1.0\",\"apkUrl\":\"http://dl.open-mp.cn/evil.apk\",\"sha256\":\"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\"}");
            fail("Expected ParseException for cleartext http apkUrl in production");
        } catch (AppUpdateManifest.ParseException expected) {
            assertTrue(expected.getMessage().contains("apkUrl"));
        }

        try {
            AppUpdateManifest.parse("{\"schema\":1,\"versionCode\":10010,\"versionName\":\"1.0\",\"apkUrl\":\"https://dl.open-mp.cn/samp.apk\"}");
            fail("Expected ParseException when direct apkUrl omits sha256");
        } catch (AppUpdateManifest.ParseException expected) {
            assertTrue(expected.getMessage().contains("sha256"));
        }
    }

    @Test
    public void allowsBrowserOnlyReleaseNoticeWithoutDirectApk() throws Exception {
        AppUpdateManifest notice = AppUpdateManifest.parse(
                "{\"schema\":1,\"versionCode\":10015,\"versionName\":\"1.0.2\",\"releasePageUrl\":\"https://open-mp.cn/download\"}");
        assertFalse(notice.hasDirectDownload());
        assertEquals("https://open-mp.cn/download", notice.releasePageUrl);
    }
}
