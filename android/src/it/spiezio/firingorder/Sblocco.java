package it.spiezio.firingorder;

import android.content.Context;
import android.provider.Settings;
import java.math.BigInteger;
import java.security.MessageDigest;
import java.util.Arrays;

/** Attivazione legata al telefono: codice = firma Ed25519 dell'ID. Qui c'e' solo la chiave pubblica. */
final class Sblocco {
    static final String PUB = "9cb2bb7851c66f47ea38c5ed612bc6d3f047a49c38bb3655aada3cfdabfebf91";
    private static final String A32 = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";

    static String idDa(String androidId) {
        try {
            byte[] h = MessageDigest.getInstance("SHA-256").digest(("firingorder:" + androidId).getBytes("UTF-8"));
            String s = b32(h);
            return s.substring(0, 4) + "-" + s.substring(4, 8) + "-" + s.substring(8, 12) + "-" + s.substring(12, 16);
        } catch (Exception e) { throw new RuntimeException(e); }
    }
    static String id(Context c) { return idDa(Settings.Secure.getString(c.getContentResolver(), Settings.Secure.ANDROID_ID)); }
    static boolean attivo(Context c) { return valido(id(c), c.getSharedPreferences("sblocco", 0).getString("codice", "")); }
    static boolean prova(Context c, String codice) {
        if (!valido(id(c), codice)) return false;
        c.getSharedPreferences("sblocco", 0).edit().putString("codice", codice).commit();
        return true;
    }

    static boolean valido(String id, String codice) {
        try {
            byte[] f = deb32(codice);
            return f != null && f.length == 64 && verifica(esa(PUB), id.getBytes("US-ASCII"), f);
        } catch (Exception e) { return false; }
    }
    static String b32(byte[] b) {
        StringBuilder s = new StringBuilder(); int buf = 0, n = 0;
        for (byte x : b) { buf = ((buf << 8) | (x & 255)) & 0xffff; n += 8; while (n >= 5) { n -= 5; s.append(A32.charAt((buf >> n) & 31)); } }
        if (n > 0) s.append(A32.charAt((buf << (5 - n)) & 31));
        return s.toString();
    }
    private static byte[] deb32(String t) {
        String s = t.toUpperCase(java.util.Locale.ROOT).replaceAll("[\\s\\-\\u2010-\\u2015\\u200B-\\u200D\\uFEFF\\u00A0]", "");
        if (s.length() != 103) return null;
        byte[] o = new byte[64]; int buf = 0, n = 0, k = 0;
        for (int i = 0; i < s.length(); i++) {
            int v = A32.indexOf(s.charAt(i)); if (v < 0) return null;
            buf = ((buf << 5) | v) & 0xffff; n += 5;
            if (n >= 8) { n -= 8; o[k++] = (byte) (buf >> n); }
        }
        return k == 64 && (buf & ((1 << n) - 1)) == 0 ? o : null;
    }
    private static byte[] esa(String h) { byte[] o = new byte[h.length() / 2]; for (int i = 0; i < o.length; i++) o[i] = (byte) Integer.parseInt(h.substring(2 * i, 2 * i + 2), 16); return o; }

    // ---- Ed25519 (RFC 8032), solo verifica, per tutte le versioni di Android
    private static final BigInteger DUE = BigInteger.valueOf(2), P = DUE.pow(255).subtract(BigInteger.valueOf(19)),
        L = DUE.pow(252).add(new BigInteger("27742317777372353535851937790883648493")),
        D = BigInteger.valueOf(-121665).multiply(BigInteger.valueOf(121666).modInverse(P)).mod(P),
        I = DUE.modPow(P.subtract(BigInteger.ONE).shiftRight(2), P);
    private static BigInteger le(byte[] b) { byte[] r = new byte[b.length]; for (int i = 0; i < b.length; i++) r[i] = b[b.length - 1 - i]; return new BigInteger(1, r); }
    private static BigInteger[] punto(byte[] b) {
        BigInteger y = le(b); boolean segno = y.testBit(255); y = y.clearBit(255);
        if (y.compareTo(P) >= 0) return null;
        BigInteger y2 = y.multiply(y).mod(P), xx = y2.subtract(BigInteger.ONE).multiply(D.multiply(y2).add(BigInteger.ONE).modInverse(P)).mod(P);
        BigInteger x = xx.modPow(P.add(BigInteger.valueOf(3)).shiftRight(3), P);
        if (x.multiply(x).subtract(xx).mod(P).signum() != 0) x = x.multiply(I).mod(P);
        if (x.multiply(x).subtract(xx).mod(P).signum() != 0 || (x.signum() == 0 && segno)) return null;
        if (x.testBit(0) != segno) x = P.subtract(x);
        return new BigInteger[]{x, y, BigInteger.ONE, x.multiply(y).mod(P)};
    }
    private static BigInteger[] somma(BigInteger[] p, BigInteger[] q) {
        BigInteger a = p[1].subtract(p[0]).multiply(q[1].subtract(q[0])).mod(P), b = p[1].add(p[0]).multiply(q[1].add(q[0])).mod(P),
            c = p[3].multiply(DUE).multiply(D).mod(P).multiply(q[3]).mod(P), d = p[2].multiply(DUE).multiply(q[2]).mod(P);
        BigInteger e = b.subtract(a), f = d.subtract(c), g = d.add(c), h = b.add(a);
        return new BigInteger[]{e.multiply(f).mod(P), g.multiply(h).mod(P), f.multiply(g).mod(P), e.multiply(h).mod(P)};
    }
    private static BigInteger[] per(BigInteger n, BigInteger[] p) {
        BigInteger[] r = {BigInteger.ZERO, BigInteger.ONE, BigInteger.ONE, BigInteger.ZERO};
        for (int i = n.bitLength() - 1; i >= 0; i--) { r = somma(r, r); if (n.testBit(i)) r = somma(r, p); }
        return r;
    }
    static boolean verifica(byte[] pub, byte[] msg, byte[] f) throws Exception {
        byte[] rb = Arrays.copyOfRange(f, 0, 32); BigInteger s = le(Arrays.copyOfRange(f, 32, 64));
        if (s.compareTo(L) >= 0) return false;
        BigInteger[] a = punto(pub), r = punto(rb); if (a == null || r == null) return false;
        MessageDigest m = MessageDigest.getInstance("SHA-512"); m.update(rb); m.update(pub); BigInteger k = le(m.digest(msg)).mod(L);
        BigInteger by = BigInteger.valueOf(4).multiply(BigInteger.valueOf(5).modInverse(P)).mod(P); byte[] bb = new byte[32]; byte[] yb = by.toByteArray();
        for (int i = 0; i < 32 && i < yb.length; i++) bb[i] = yb[yb.length - 1 - i];
        BigInteger[] x = per(s, punto(bb)), y = somma(r, per(k, a));
        return x[0].multiply(y[2]).subtract(y[0].multiply(x[2])).mod(P).signum() == 0 && x[1].multiply(y[2]).subtract(y[1].multiply(x[2])).mod(P).signum() == 0;
    }
    private Sblocco() {}
}
