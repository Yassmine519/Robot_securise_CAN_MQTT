// Résumé d'une session du jeu de données IDS.
// Usage : node analyse_session.js <fichier_telemetrie.jsonl>
const fs = require("fs");
const f = process.argv[2];
const lignes = fs.readFileSync(f, "utf8").trim().split("\n").map(l => JSON.parse(l));
const n = lignes.length;
const duree = (lignes[n - 1].tr - lignes[0].tr) / 1000;
const compte = (cle) => lignes.reduce((m, l) => { const v = String(l[cle]); m[v] = (m[v] || 0) + 1; return m; }, {});
const enMouvement = lignes.filter(l => Math.abs(l.rpm_l) > 1 || Math.abs(l.rpm_r) > 1).length;
const dts = lignes.slice(1).map(l => l.dt);
const silences = dts.filter(d => d > 1000).length;
const pct = (x) => (100 * x / n).toFixed(1) + " %";
console.log(`Fichier : ${f}`);
console.log(`Lignes : ${n} | durée : ${(duree / 60).toFixed(1)} min | débit moyen : ${(n / duree).toFixed(2)} lignes/s`);
console.log(`Robot en mouvement : ${pct(enMouvement)} des lignes | à l'arrêt : ${pct(n - enMouvement)}`);
console.log(`Modes : ${JSON.stringify(compte("mode"))}`);
console.log(`Étiquettes : ${JSON.stringify(compte("label"))}`);
console.log(`CAN : ${JSON.stringify(compte("can"))} | ultra_ok : ${JSON.stringify(compte("ultra_ok"))}`);
console.log(`Gyrophare commandé : ${JSON.stringify(compte("gyro_cmd"))} | affiché : ${JSON.stringify(compte("gyro"))}`);
console.log(`Silences > 1 s entre deux messages : ${silences} | plus long : ${Math.max(...dts)} ms`);
let sauts = 0; for (let i = 1; i < n; i++) if (lignes[i].seq !== lignes[i - 1].seq + 1) sauts++;
console.log(`Sauts de numéro de séquence : ${sauts}`);
const rej = lignes[n - 1].can_rej - lignes[0].can_rej, txe = Math.max(...lignes.map(l => l.can_tx_err));
console.log(`Trames CAN rejetées pendant la session : ${rej} | erreur d'émission max : ${txe}`);
