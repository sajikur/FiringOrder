# Firing Order per Windows e Android

Interfacce in italiano per [Firing Order](https://github.com/Meenic/firing-order) di Meenic (licenza MIT). Ideate da Mario Spiezio.

Ogni 6 ore il repository controlla l'originale: se è cambiato ricompila le due app, le prova e le pubblica nelle Release, da cui si aggiornano da sole.

- `original/`: il simulatore, senza modifiche
- `windows/`, `android/`: le interfacce
- `strumenti/compila.sh`: compila e prova; `strumenti/firma.sh`: firma e prepara la pubblicazione
