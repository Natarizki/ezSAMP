package com.sampmobile.launcher.update;

import java.util.ArrayList;
import java.util.Collections;
import java.util.LinkedHashMap;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;

/**
 * Pure-Java parser and decision model for the client self-update manifest ({@code latest.json}).
 *
 * Uses zero Android-only APIs (no stubbed {@code org.json}) so the exact production parser runs
 * verbatim inside host JVM unit tests as well as on Android.
 *
 * The update feeds live in the ezSAMP GitHub repository, so publishing a release
 * is enough to make every installed client see it. The APK download URL lives
 * inside the JSON rather than in the client binary, so mirrors can be added or
 * swapped at any time without releasing a new client first.
 */
public final class AppUpdateManifest {

    public static final int SCHEMA = 1;

    // update/latest.json on the main branch of the ezSAMP repository.
    public static final String DEFAULT_PRIMARY_URL = "https://raw.githubusercontent.com/Natarizki/ezSAMP/main/update/latest.json";
    // jsDelivr mirrors the same file with a different CDN/region footprint.
    public static final String DEFAULT_FALLBACK_URL = "https://cdn.jsdelivr.net/gh/Natarizki/ezSAMP@main/update/latest.json";
    public static final String DEFAULT_RELEASE_PAGE = "https://github.com/Natarizki/ezSAMP/releases";

    public final int schema;
    public final int versionCode;
    public final String versionName;
    public final int minVersionCode;
    public final String apkUrl;
    public final List<String> fallbackUrls;
    public final String sha256;
    public final long sizeBytes;
    public final String changelogZh;
    public final String changelogEn;
    public final String releasePageUrl;

    private AppUpdateManifest(
            int schema,
            int versionCode,
            String versionName,
            int minVersionCode,
            String apkUrl,
            List<String> fallbackUrls,
            String sha256,
            long sizeBytes,
            String changelogZh,
            String changelogEn,
            String releasePageUrl) {
        this.schema = schema;
        this.versionCode = versionCode;
        this.versionName = versionName;
        this.minVersionCode = minVersionCode;
        this.apkUrl = apkUrl;
        this.fallbackUrls = Collections.unmodifiableList(fallbackUrls);
        this.sha256 = sha256;
        this.sizeBytes = sizeBytes;
        this.changelogZh = changelogZh;
        this.changelogEn = changelogEn;
        this.releasePageUrl = releasePageUrl;
    }

    /**
     * Resolves the ordered list of manifest URLs to probe.
     * If a build-time override URL is configured (e.g. local test server), it is tried first,
     * followed by the permanent ezSAMP GitHub primary and jsDelivr fallback URLs.
     */
    public static List<String> resolveManifestUrls(String overrideUrl) {
        return resolveManifestUrls(overrideUrl, false);
    }

    public static List<String> resolveManifestUrls(String overrideUrl, boolean allowCleartext) {
        Set<String> urls = new LinkedHashSet<>();
        if (isValidUpdateUrl(overrideUrl, allowCleartext)) {
            urls.add(overrideUrl.trim());
        }
        urls.add(DEFAULT_PRIMARY_URL);
        urls.add(DEFAULT_FALLBACK_URL);
        return new ArrayList<>(urls);
    }

    public static AppUpdateManifest parse(String json) throws ParseException {
        return parse(json, false);
    }

    public static AppUpdateManifest parse(String json, boolean allowCleartext) throws ParseException {
        if (json == null || json.trim().isEmpty()) {
            throw new ParseException("Empty update manifest");
        }
        final Map<String, Object> root = new MiniJsonReader(json).parseRootObject();

        int schema = optInt(root, "schema", -1);
        if (schema != SCHEMA) {
            throw new ParseException("Unsupported update manifest schema: " + schema);
        }

        int versionCode = optInt(root, "versionCode", 0);
        if (versionCode <= 0) {
            throw new ParseException("Missing or invalid versionCode");
        }

        String versionName = optString(root, "versionName").trim();
        if (versionName.isEmpty()) {
            throw new ParseException("Missing versionName");
        }

        int minVersionCode = Math.max(0, optInt(root, "minVersionCode", 0));

        String apkUrl = optString(root, "apkUrl").trim();
        if (!apkUrl.isEmpty() && !isValidUpdateUrl(apkUrl, allowCleartext)) {
            throw new ParseException("Invalid or insecure apkUrl (HTTPS required)");
        }

        List<String> fallbacks = new ArrayList<>();
        Object fbObj = root.get("fallbackUrls");
        if (fbObj instanceof List<?>) {
            for (Object item : (List<?>) fbObj) {
                if (item instanceof String) {
                    String u = ((String) item).trim();
                    if (isValidUpdateUrl(u, allowCleartext) && !u.equals(apkUrl) && !fallbacks.contains(u)) {
                        fallbacks.add(u);
                    }
                }
            }
        }

        String releasePageUrl = optString(root, "releasePageUrl").trim();
        if (!isValidUpdateUrl(releasePageUrl, allowCleartext)) {
            releasePageUrl = DEFAULT_RELEASE_PAGE;
        }

        if (apkUrl.isEmpty() && fallbacks.isEmpty() && releasePageUrl.isEmpty()) {
            throw new ParseException("Manifest contains neither apkUrl nor releasePageUrl");
        }

        String sha256 = optString(root, "sha256").trim().toLowerCase(Locale.US);
        if ((!apkUrl.isEmpty() || !fallbacks.isEmpty()) && sha256.isEmpty()) {
            throw new ParseException("Direct apkUrl requires non-empty sha256 digest");
        }
        if (!sha256.isEmpty() && !isValidSha256Hex(sha256)) {
            throw new ParseException("Invalid sha256 hex digest");
        }

        long sizeBytes = Math.max(0L, optLong(root, "sizeBytes", 0L));

        String changelogGeneric = optString(root, "changelog").trim();
        String changelogZh = optString(root, "changelogZh").trim();
        String changelogEn = optString(root, "changelogEn").trim();
        if (changelogZh.isEmpty()) changelogZh = changelogGeneric;
        if (changelogEn.isEmpty()) changelogEn = changelogGeneric;

        return new AppUpdateManifest(
                schema,
                versionCode,
                versionName,
                minVersionCode,
                apkUrl,
                fallbacks,
                sha256,
                sizeBytes,
                changelogZh,
                changelogEn,
                releasePageUrl);
    }

    public boolean isUpdateAvailable(int currentVersionCode) {
        return versionCode > currentVersionCode;
    }

    public boolean isMandatory(int currentVersionCode) {
        return minVersionCode > 0 && currentVersionCode < minVersionCode;
    }

    public boolean hasDirectDownload() {
        return !allDownloadUrls().isEmpty() && isValidSha256Hex(sha256);
    }

    public List<String> allDownloadUrls() {
        List<String> out = new ArrayList<>();
        if (!apkUrl.isEmpty()) {
            out.add(apkUrl);
        }
        for (String u : fallbackUrls) {
            if (!u.isEmpty() && !out.contains(u)) {
                out.add(u);
            }
        }
        return out;
    }

    public String localizedChangelog(boolean english) {
        if (english) {
            return !changelogEn.isEmpty() ? changelogEn : changelogZh;
        }
        return !changelogZh.isEmpty() ? changelogZh : changelogEn;
    }

    public static boolean isValidHttpsUrl(String url) {
        if (url == null) return false;
        String trimmed = url.trim().toLowerCase(Locale.US);
        return trimmed.startsWith("https://") && trimmed.length() > "https://".length();
    }

    public static boolean isValidUpdateUrl(String url, boolean allowCleartext) {
        if (isValidHttpsUrl(url)) return true;
        if (!allowCleartext || url == null) return false;
        String trimmed = url.trim().toLowerCase(Locale.US);
        return trimmed.startsWith("http://") && trimmed.length() > "http://".length();
    }

    public static boolean isValidSha256Hex(String hex) {
        if (hex == null || hex.length() != 64) return false;
        for (int i = 0; i < 64; i++) {
            char c = hex.charAt(i);
            boolean ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
            if (!ok) return false;
        }
        return true;
    }

    private static String optString(Map<String, Object> map, String key) {
        Object v = map.get(key);
        return (v instanceof String) ? (String) v : "";
    }

    private static int optInt(Map<String, Object> map, String key, int def) {
        Object v = map.get(key);
        if (v instanceof Number) return ((Number) v).intValue();
        return def;
    }

    private static long optLong(Map<String, Object> map, String key, long def) {
        Object v = map.get(key);
        if (v instanceof Number) return ((Number) v).longValue();
        return def;
    }

    // Minimal RFC 8259 JSON parser (zero external deps, runs identically on Android and host JVM).
    private static final class MiniJsonReader {
        private final String src;
        private int pos;

        MiniJsonReader(String src) {
            this.src = src;
            this.pos = 0;
            // Strip optional UTF-8 BOM
            if (!src.isEmpty() && src.charAt(0) == '\uFEFF') {
                this.pos = 1;
            }
        }

        Map<String, Object> parseRootObject() throws ParseException {
            skipWs();
            if (pos >= src.length() || src.charAt(pos) != '{') {
                throw new ParseException("Expected JSON object");
            }
            Map<String, Object> obj = readObject(0);
            skipWs();
            if (pos != src.length()) {
                throw new ParseException("Trailing characters after JSON object");
            }
            return obj;
        }

        private Map<String, Object> readObject(int depth) throws ParseException {
            if (depth > 16) throw new ParseException("JSON nesting too deep");
            expect('{');
            Map<String, Object> map = new LinkedHashMap<>();
            skipWs();
            if (peek('}')) {
                pos++;
                return map;
            }
            while (true) {
                skipWs();
                String key = readString();
                skipWs();
                expect(':');
                Object val = readValue(depth + 1);
                map.put(key, val);
                skipWs();
                if (peek('}')) {
                    pos++;
                    return map;
                }
                expect(',');
            }
        }

        private List<Object> readArray(int depth) throws ParseException {
            if (depth > 16) throw new ParseException("JSON nesting too deep");
            expect('[');
            List<Object> list = new ArrayList<>();
            skipWs();
            if (peek(']')) {
                pos++;
                return list;
            }
            while (true) {
                list.add(readValue(depth + 1));
                skipWs();
                if (peek(']')) {
                    pos++;
                    return list;
                }
                expect(',');
            }
        }

        private Object readValue(int depth) throws ParseException {
            skipWs();
            if (pos >= src.length()) throw new ParseException("Unexpected end of JSON");
            char c = src.charAt(pos);
            if (c == '"') return readString();
            if (c == '{') return readObject(depth);
            if (c == '[') return readArray(depth);
            if (c == 't' && src.startsWith("true", pos)) {
                pos += 4;
                return Boolean.TRUE;
            }
            if (c == 'f' && src.startsWith("false", pos)) {
                pos += 5;
                return Boolean.FALSE;
            }
            if (c == 'n' && src.startsWith("null", pos)) {
                pos += 4;
                return null;
            }
            if (c == '-' || (c >= '0' && c <= '9')) {
                return readNumber();
            }
            throw new ParseException("Unexpected token at offset " + pos);
        }

        private String readString() throws ParseException {
            expect('"');
            StringBuilder sb = new StringBuilder();
            while (pos < src.length()) {
                char c = src.charAt(pos++);
                if (c == '"') return sb.toString();
                if (c == '\\') {
                    if (pos >= src.length()) throw new ParseException("Unterminated escape");
                    char esc = src.charAt(pos++);
                    switch (esc) {
                        case '"': sb.append('"'); break;
                        case '\\': sb.append('\\'); break;
                        case '/': sb.append('/'); break;
                        case 'b': sb.append('\b'); break;
                        case 'f': sb.append('\f'); break;
                        case 'n': sb.append('\n'); break;
                        case 'r': sb.append('\r'); break;
                        case 't': sb.append('\t'); break;
                        case 'u':
                            if (pos + 4 > src.length()) throw new ParseException("Invalid unicode escape");
                            String hex = src.substring(pos, pos + 4);
                            pos += 4;
                            try {
                                sb.append((char) Integer.parseInt(hex, 16));
                            } catch (NumberFormatException e) {
                                throw new ParseException("Invalid unicode escape: " + hex);
                            }
                            break;
                        default:
                            throw new ParseException("Unknown escape: \\" + esc);
                    }
                } else {
                    sb.append(c);
                }
            }
            throw new ParseException("Unterminated JSON string");
        }

        private Number readNumber() throws ParseException {
            int start = pos;
            if (pos < src.length() && src.charAt(pos) == '-') pos++;
            boolean hasDigits = false;
            while (pos < src.length() && src.charAt(pos) >= '0' && src.charAt(pos) <= '9') {
                hasDigits = true;
                pos++;
            }
            boolean isFloat = false;
            if (pos < src.length() && src.charAt(pos) == '.') {
                isFloat = true;
                pos++;
                while (pos < src.length() && src.charAt(pos) >= '0' && src.charAt(pos) <= '9') {
                    pos++;
                }
            }
            if (pos < src.length() && (src.charAt(pos) == 'e' || src.charAt(pos) == 'E')) {
                isFloat = true;
                pos++;
                if (pos < src.length() && (src.charAt(pos) == '+' || src.charAt(pos) == '-')) pos++;
                while (pos < src.length() && src.charAt(pos) >= '0' && src.charAt(pos) <= '9') {
                    pos++;
                }
            }
            if (!hasDigits) throw new ParseException("Invalid number at offset " + start);
            String token = src.substring(start, pos);
            try {
                return isFloat ? Double.valueOf(token) : Long.valueOf(token);
            } catch (NumberFormatException e) {
                throw new ParseException("Malformed number: " + token);
            }
        }

        private void skipWs() {
            while (pos < src.length()) {
                char c = src.charAt(pos);
                if (c == ' ' || c == '\t' || c == '\r' || c == '\n') pos++;
                else break;
            }
        }

        private boolean peek(char ch) {
            return pos < src.length() && src.charAt(pos) == ch;
        }

        private void expect(char ch) throws ParseException {
            if (pos >= src.length() || src.charAt(pos) != ch) {
                throw new ParseException("Expected '" + ch + "' at offset " + pos);
            }
            pos++;
        }
    }

    public static final class ParseException extends Exception {
        public ParseException(String message) {
            super(message);
        }
    }
}
