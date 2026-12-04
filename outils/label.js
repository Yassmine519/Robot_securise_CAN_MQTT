// Change l'étiquette du jeu de données IDS en cours d'enregistrement.
// Usage : node label.js <etiquette>      ex. node label.js normal   |   node label.js mqtt_fausse_position
const mqtt = require("C:/Users/yesmi/Downloads/projettttt/dashboard/node_modules/mqtt");
const etiquette = process.argv[2] || "normal";
const c = mqtt.connect("mqtt://127.0.0.1:1883", { clientId: "ids-label-" + Date.now() });
c.on("connect", () => c.publish("ids/label", etiquette, () => { console.log("etiquette = " + etiquette); c.end(); }));
setTimeout(() => process.exit(1), 5000);
