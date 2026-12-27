package local.a5100.photosync;

import android.content.Context;
import java.io.IOException;
import org.json.JSONException;
import org.json.JSONObject;

final class Config {
    final String clientId;
    final String clientSecret;
    final String refreshToken;
    final String tokenUrl;
    final String apiBase;

    private Config(JSONObject json) throws JSONException {
        clientId = json.getString("clientId");
        clientSecret = json.getString("clientSecret");
        refreshToken = json.getString("refreshToken");
        tokenUrl = json.getString("tokenUrl");
        apiBase = json.getString("apiBase");
    }

    static Config load(Context context) throws IOException {
        try {
            return new Config(new JSONObject(Streams.readText(context.getAssets().open("config.json"))));
        } catch (JSONException e) {
            throw new IOException("bad config.json: " + e.getMessage());
        }
    }
}
