package it.spiezio.firingorder;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageInstaller;

/** Risposta di Android durante l'installazione: prima chiede conferma, poi dice com'e' andata. */
public class Esito extends BroadcastReceiver {
    @Override public void onReceive(Context c, Intent i) {
        int s = i.getIntExtra(PackageInstaller.EXTRA_STATUS, PackageInstaller.STATUS_FAILURE); MainActivity a = MainActivity.viva;
        if (s == PackageInstaller.STATUS_PENDING_USER_ACTION) {
            Intent q = i.getParcelableExtra(Intent.EXTRA_INTENT);
            if (q != null) { if (a != null) a.startActivity(q); else c.startActivity(q.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)); }
        } else if (s != PackageInstaller.STATUS_SUCCESS && a != null)
            Aggiornatore.errore(a, s == PackageInstaller.STATUS_FAILURE_ABORTED ? "Installazione annullata." : "Android non ha installato l'aggiornamento: " + i.getStringExtra(PackageInstaller.EXTRA_STATUS_MESSAGE));
    }
}
