package it.spiezio.firingorder;

import android.app.Activity;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.ContentValues;
import android.content.Context;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.os.ParcelFileDescriptor;
import android.provider.MediaStore;
import android.util.Base64;
import android.view.HapticFeedbackConstants;
import android.view.View;
import android.view.WindowManager;
import android.webkit.JavascriptInterface;
import android.webkit.ValueCallback;
import android.webkit.WebResourceRequest;
import android.webkit.WebResourceResponse;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import java.io.ByteArrayInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;

public class MainActivity extends Activity {
    static final String VERSIONE = "1.2.@BUILD@", SITO = "appassets.androidplatform.net", BASE = "https://" + SITO + "/";
    private WebView web;
    private volatile boolean attivo;

    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        setVolumeControlStream(android.media.AudioManager.STREAM_MUSIC);
        attivo = Sblocco.attivo(this); viva = this;
        web = new WebView(this);
        web.setBackgroundColor(0xff17191a);
        WebSettings s = web.getSettings();
        s.setJavaScriptEnabled(true); s.setDomStorageEnabled(true); s.setMediaPlaybackRequiresUserGesture(false);
        s.setAllowFileAccess(false); s.setAllowContentAccess(false); s.setTextZoom(100);
        web.setOverScrollMode(View.OVER_SCROLL_NEVER); web.setLongClickable(true);
        web.addJavascriptInterface(new Ponte(), "F");
        web.setWebViewClient(new Risorse());
        setContentView(web);
        web.loadUrl(BASE + (attivo ? "index.html" : "sblocco.html"));
    }

    /** La pagina usa solo i file dentro l'APK. In rete va soltanto Aggiornatore. */
    private final class Risorse extends WebViewClient {
        @Override public WebResourceResponse shouldInterceptRequest(WebView v, WebResourceRequest r) {
            Uri u = r.getUrl(); String f = u.getPath() == null ? "" : u.getPath().replaceFirst("^/", "");
            boolean libero = f.equals("sblocco.html") || f.equals("stile.css") || f.endsWith(".ttf");
            if (SITO.equals(u.getHost()) && (libero || attivo) && !f.contains("..")) try {
                InputStream in = getAssets().open("www/" + f);
                String t = f.endsWith(".html") ? "text/html" : f.endsWith(".js") ? "text/javascript" : f.endsWith(".css") ? "text/css"
                    : f.endsWith(".wasm") ? "application/wasm" : f.endsWith(".ttf") ? "font/ttf" : "text/plain";
                return new WebResourceResponse(t, t.startsWith("text") ? "utf-8" : null, in);
            } catch (Exception e) { /* sotto: non trovato */ }
            return new WebResourceResponse("text/plain", "utf-8", 404, "Not Found", null, new ByteArrayInputStream(new byte[0]));
        }
        @Override public boolean shouldOverrideUrlLoading(WebView v, String u) { return !SITO.equals(Uri.parse(u).getHost()); }
    }

    static MainActivity viva;
    void agg(final org.json.JSONObject o) { runOnUiThread(new Runnable() { @Override public void run() { js("window.agg&&agg(" + o + ")"); } }); }
    private void js(String x) { web.evaluateJavascript(x, null); }
    @Override protected void onPause() { js("window.pausa&&pausa()"); super.onPause(); }
    @Override protected void onResume() { super.onResume(); js("window.riprendi&&riprendi()"); }
    @Override protected void onDestroy() { if (viva == this) viva = null; web.destroy(); super.onDestroy(); }
    @Override public void onWindowFocusChanged(boolean f) {
        super.onWindowFocusChanged(f);
        if (f) web.setSystemUiVisibility(attivo ? View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY | View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION : 0);
    }
    @Override public void onBackPressed() {
        web.evaluateJavascript("!!(window.indietro&&indietro())", new ValueCallback<String>() {
            @Override public void onReceiveValue(String v) { if (!"true".equals(v)) finish(); }
        });
    }

    private final class Ponte {
        private Uri uri; private ParcelFileDescriptor pfd; private FileOutputStream out; private int scritti;

        @JavascriptInterface public String versione() { return VERSIONE; }
        @JavascriptInterface public String id() { return Sblocco.id(MainActivity.this); }
        @JavascriptInterface public boolean sblocca(String c) {
            if (c == null || !Sblocco.prova(MainActivity.this, c)) return false;
            attivo = true;
            runOnUiThread(new Runnable() { @Override public void run() { onWindowFocusChanged(true); } });
            return true;
        }
        @JavascriptInterface public void invia(String id) {
            Intent i = new Intent(Intent.ACTION_SEND).setType("text/plain").putExtra(Intent.EXTRA_TEXT, "Firing Order, ID del mio telefono: " + id);
            startActivity(Intent.createChooser(i, "Invia ID"));
        }
        @JavascriptInterface public void copia(String t) { ((ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE)).setPrimaryClip(ClipData.newPlainText("ID", t)); }
        @JavascriptInterface public String incolla() {
            ClipData c = ((ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE)).getPrimaryClip();
            return c == null || c.getItemCount() == 0 ? "" : String.valueOf(c.getItemAt(0).coerceToText(MainActivity.this));
        }
        @JavascriptInterface public void aggControlla() { if (attivo) Aggiornatore.controlla(MainActivity.this); }
        @JavascriptInterface public void aggInstalla() { if (attivo) Aggiornatore.installa(MainActivity.this); }
        @JavascriptInterface public void tic() {
            runOnUiThread(new Runnable() { @Override public void run() { web.performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY); } });
        }

        // ---- registrazione WAV in Music/Firing Order
        private byte[] testata() {
            ByteBuffer b = ByteBuffer.allocate(44).order(ByteOrder.LITTLE_ENDIAN);
            b.put("RIFF".getBytes()).putInt(36 + scritti).put("WAVEfmt ".getBytes()).putInt(16).putShort((short) 1).putShort((short) 2)
             .putInt(48000).putInt(192000).putShort((short) 4).putShort((short) 16).put("data".getBytes()).putInt(scritti);
            return b.array();
        }
        @JavascriptInterface public synchronized boolean recInizio(String nome) {
            if (!attivo) return false;
            try {
                scarta();
                ContentValues v = new ContentValues();
                v.put("_display_name", nome + " " + new SimpleDateFormat("yyyy-MM-dd HH.mm.ss", Locale.ITALY).format(new Date()) + ".wav");
                v.put("mime_type", "audio/x-wav"); v.put("relative_path", "Music/Firing Order"); v.put("is_pending", 1);
                uri = getContentResolver().insert(MediaStore.Audio.Media.EXTERNAL_CONTENT_URI, v);
                pfd = getContentResolver().openFileDescriptor(uri, "rw"); out = new FileOutputStream(pfd.getFileDescriptor());
                scritti = 0; out.write(testata()); return true;
            } catch (Exception e) { scarta(); return false; }
        }
        @JavascriptInterface public synchronized void recDati(String b64) {
            if (out == null) return;
            try { byte[] d = Base64.decode(b64, Base64.DEFAULT); out.write(d); scritti += d.length; } catch (Exception e) { scarta(); }
        }
        @JavascriptInterface public synchronized String recFine() {
            if (out == null) return "";
            try {
                out.getChannel().position(0); out.write(testata()); out.close(); pfd.close(); out = null;
                ContentValues v = new ContentValues(); v.put("is_pending", 0); getContentResolver().update(uri, v, null, null);
                String u = uri.toString(); uri = null; return u;
            } catch (Exception e) { scarta(); return ""; }
        }
        private void scarta() {
            try { if (out != null) out.close(); if (pfd != null) pfd.close(); if (uri != null) getContentResolver().delete(uri, null, null); } catch (Exception e) { /* niente da fare */ }
            out = null; pfd = null; uri = null;
        }
        @JavascriptInterface public void condividi(String u) {
            Uri x = Uri.parse(u); Intent i = new Intent(Intent.ACTION_SEND).setType("audio/x-wav").putExtra(Intent.EXTRA_STREAM, x).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
            i.setClipData(ClipData.newRawUri("", x)); startActivity(Intent.createChooser(i, "Condividi"));
        }
    }
}
