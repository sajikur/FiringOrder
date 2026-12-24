package it.spiezio.firingorder;

import android.app.PendingIntent;
import android.content.Intent;
import android.content.pm.PackageInstaller;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.security.MessageDigest;
import org.json.JSONObject;

/** Cerca, scarica e fa installare gli aggiornamenti. Android accetta solo APK firmati con la stessa chiave. */
final class Aggiornatore {
    static final int BUILD = @BUILD@;
    static final String BASE = "@BASE@";
    interface Avanza { void a(int percento); }
    private static boolean occupato; private static String file, sha;

    static HttpURLConnection apri(String url) throws Exception {
        for (int i = 0; i < 6; i++) {
            HttpURLConnection c = (HttpURLConnection) new URL(url).openConnection();
            c.setConnectTimeout(10000); c.setReadTimeout(20000); c.setUseCaches(false); c.setInstanceFollowRedirects(false); c.setRequestProperty("User-Agent", "FiringOrder");
            int k = c.getResponseCode();
            if (k >= 300 && k < 400) { url = new URL(new URL(url), c.getHeaderField("Location")).toString(); c.disconnect(); if (BASE.startsWith("https") && !url.startsWith("https:")) throw new Exception("indirizzo non sicuro"); continue; }
            if (k != 200) { c.disconnect(); throw new Exception("risposta " + k); }
            return c;
        }
        throw new Exception("troppi rinvii");
    }
    static String testo(String url) throws Exception {
        HttpURLConnection c = apri(url); InputStream in = c.getInputStream(); ByteArrayOutputStream o = new ByteArrayOutputStream(); byte[] b = new byte[8192]; int n;
        while ((n = in.read(b)) > 0) { o.write(b, 0, n); if (o.size() > 1 << 20) throw new Exception("risposta troppo lunga"); }
        in.close(); return o.toString("UTF-8");
    }
    static void scarica(String url, File f, String sha256, Avanza av) throws Exception {
        HttpURLConnection c = apri(url); int tot = c.getContentLength(), fatti = 0, ult = -1; MessageDigest m = MessageDigest.getInstance("SHA-256"); InputStream in = c.getInputStream(); OutputStream o = new FileOutputStream(f);
        try { byte[] b = new byte[65536]; int n; while ((n = in.read(b)) > 0) { o.write(b, 0, n); m.update(b, 0, n); fatti += n; int p = tot > 0 ? (int) (fatti * 100L / tot) : 0; if (p != ult) av.a(ult = p); } } finally { o.close(); in.close(); }
        StringBuilder s = new StringBuilder(); for (byte x : m.digest()) s.append(String.format("%02x", x));
        if (!s.toString().equals(sha256)) { f.delete(); throw new Exception("file non integro"); }
    }

    private static JSONObject st(String s) { try { return new JSONObject().put("st", s); } catch (Exception e) { return new JSONObject(); } }
    static void errore(MainActivity a, String t) { try { a.agg(st("errore").put("errore", t)); } catch (Exception e) { /* impossibile */ } }

    static synchronized void controlla(final MainActivity a) {
        if (occupato) return; occupato = true; a.agg(st("controllo"));
        new Thread() { @Override public void run() {
            try {
                JSONObject j = new JSONObject(testo(BASE + "versione.json"));
                if (j.getInt("build") > BUILD) { JSONObject k = j.getJSONObject("apk"); file = k.getString("file"); sha = k.getString("sha256"); a.agg(st("disponibile").put("versione", j.getString("versione"))); }
                else a.agg(st("aggiornata"));
            } catch (Exception e) { errore(a, "Controllo non riuscito: verifica la connessione e riprova."); }
            occupato = false;
        } }.start();
    }
    static synchronized void installa(final MainActivity a) {
        if (occupato || file == null) return; occupato = true;
        new Thread() { @Override public void run() {
            File f = new File(a.getCacheDir(), "aggiornamento.apk"); PackageInstaller.Session s = null;
            try {
                scarica(BASE + file, f, sha, new Avanza() { @Override public void a(int p) { try { a.agg(st("scarico").put("perc", p)); } catch (Exception e) { /* solo grafica */ } } });
                a.agg(st("installo"));
                PackageInstaller pi = a.getPackageManager().getPackageInstaller(); PackageInstaller.SessionParams par = new PackageInstaller.SessionParams(PackageInstaller.SessionParams.MODE_FULL_INSTALL); par.setAppPackageName(a.getPackageName());
                int id = pi.createSession(par); s = pi.openSession(id); OutputStream o = s.openWrite("app", 0, f.length()); InputStream in = new FileInputStream(f); byte[] b = new byte[65536]; int n; while ((n = in.read(b)) > 0) o.write(b, 0, n); s.fsync(o); o.close(); in.close();
                PendingIntent p = PendingIntent.getBroadcast(a, id, new Intent(a, Esito.class), PendingIntent.FLAG_UPDATE_CURRENT | (1 << 25) /* FLAG_MUTABLE: ci scrive il sistema */);
                s.commit(p.getIntentSender());
            } catch (Exception e) { if (s != null) s.abandon(); errore(a, "Aggiornamento non riuscito (" + e.getMessage() + "). La versione attuale resta com'è."); }
            finally { f.delete(); occupato = false; }
        } }.start();
    }
    private Aggiornatore() {}
}
