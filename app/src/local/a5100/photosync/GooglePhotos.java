package local.a5100.photosync;

import android.os.SystemClock;
import java.io.ByteArrayInputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.net.URLEncoder;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

final class GooglePhotos {
    /** Google answered, and refused this one photo. Other photos can still succeed. */
    static final class RejectedException extends Exception {
        RejectedException(String message) {
            super(message);
        }
    }

    private static final int TIMEOUT_MS = 60000;
    private static final long TOKEN_MARGIN_MS = 5 * 60000;

    private final Config config;
    private String accessToken;
    private long tokenExpiresAt;

    GooglePhotos(Config config) {
        this.config = config;
    }

    void upload(File file) throws IOException, RejectedException {
        try {
            String type = file.getName().toLowerCase(java.util.Locale.US).endsWith(".arw") ? "image/x-sony-arw" : "image/jpeg";
            HttpURLConnection bytes = open(config.apiBase + "/uploads", "application/octet-stream");
            bytes.setRequestProperty("Authorization", "Bearer " + accessToken());
            bytes.setRequestProperty("X-Goog-Upload-Content-Type", type);
            bytes.setRequestProperty("X-Goog-Upload-Protocol", "raw");
            String uploadToken = send(bytes, new FileInputStream(file), (int) file.length());

            JSONObject item = new JSONObject().put("simpleMediaItem",
                    new JSONObject().put("uploadToken", uploadToken).put("fileName", file.getName()));
            byte[] body = new JSONObject().put("newMediaItems", new JSONArray().put(item)).toString().getBytes("UTF-8");
            HttpURLConnection create = open(config.apiBase + "/mediaItems:batchCreate", "application/json");
            create.setRequestProperty("Authorization", "Bearer " + accessToken());
            JSONObject result = new JSONObject(send(create, new ByteArrayInputStream(body), body.length))
                    .getJSONArray("newMediaItemResults").getJSONObject(0);
            JSONObject created = result.optJSONObject("mediaItem");
            if (created == null || created.optString("id").length() == 0) {
                throw new RejectedException(String.valueOf(result.opt("status")));
            }
        } catch (JSONException e) {
            throw new IOException("unexpected answer: " + e.getMessage());
        }
    }

    private String accessToken() throws IOException, JSONException {
        if (accessToken == null || SystemClock.elapsedRealtime() > tokenExpiresAt) {
            byte[] form = ("grant_type=refresh_token"
                    + "&client_id=" + URLEncoder.encode(config.clientId, "UTF-8")
                    + "&client_secret=" + URLEncoder.encode(config.clientSecret, "UTF-8")
                    + "&refresh_token=" + URLEncoder.encode(config.refreshToken, "UTF-8")).getBytes("UTF-8");
            HttpURLConnection connection = open(config.tokenUrl, "application/x-www-form-urlencoded");
            JSONObject answer = new JSONObject(send(connection, new ByteArrayInputStream(form), form.length));
            accessToken = answer.getString("access_token");
            tokenExpiresAt = SystemClock.elapsedRealtime() + answer.getLong("expires_in") * 1000 - TOKEN_MARGIN_MS;
        }
        return accessToken;
    }

    private static HttpURLConnection open(String url, String contentType) throws IOException {
        HttpURLConnection connection = (HttpURLConnection) new URL(url).openConnection();
        connection.setConnectTimeout(TIMEOUT_MS);
        connection.setReadTimeout(TIMEOUT_MS);
        connection.setRequestMethod("POST");
        connection.setDoOutput(true);
        connection.setRequestProperty("Content-Type", contentType);
        return connection;
    }

    private static String send(HttpURLConnection connection, InputStream body, int length) throws IOException {
        try {
            connection.setFixedLengthStreamingMode(length);
            OutputStream out = connection.getOutputStream();
            Streams.copy(body, out);
            out.close();
            int code = connection.getResponseCode();
            InputStream answer = code < 400 ? connection.getInputStream() : connection.getErrorStream();
            String text = answer == null ? "" : Streams.readText(answer);
            if (code >= 400) {
                throw new IOException("HTTP " + code + " from " + connection.getURL().getPath() + ": " + text.replaceAll("\\s+", " "));
            }
            return text;
        } finally {
            body.close();
            connection.disconnect();
        }
    }
}
