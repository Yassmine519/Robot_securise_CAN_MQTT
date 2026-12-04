// =====================================================================
//  Page web de l'ESP d'attaque (http://192.168.4.1) — refaite le 02/12/2026 pour être plus claire.
//  Deux parties : « Ce que l'espion voit » (vol de données) et « Attaques » (une carte par attaque).
//  Mêmes adresses qu'avant : /data (état, JSON) et /attack?type=vert|blanc|rouge|flood|off.
// =====================================================================
#pragma once

const char PAGE[] PROGMEM = R"HTML(<!doctype html><html lang=fr><head><meta charset=utf-8>
<meta name=viewport content='width=device-width,initial-scale=1'><title>ESPION CAN</title><style>
*{box-sizing:border-box}
body{font-family:system-ui,sans-serif;background:#0f141d;color:#e8edf6;margin:0;padding:12px;max-width:720px;margin:auto}
h1{color:#ff5a5a;font-size:20px;margin:4px 0}
h2{font-size:15px;margin:18px 0 4px;color:#ffb84d}
.expl{font-size:12.5px;color:#9aa4b8;margin:0 0 8px}
.carte{background:#1b2230;border-radius:10px;padding:10px 12px;margin:8px 0}
.bandeau{border-radius:10px;padding:9px 12px;margin:6px 0;font-size:14px;font-weight:600}
.b-ok{background:#123a24;color:#7ef0a8}.b-ko{background:#4a1616;color:#ff9a9a}.b-av{background:#4a3a12;color:#ffd27a}
.ligne{display:flex;gap:8px;flex-wrap:wrap}
.case{flex:1;min-width:140px;background:#141a25;border-radius:8px;padding:8px 10px}
.case small{display:block;color:#8a93a6;font-size:11.5px}
.case b{font-size:17px}
.pastille{display:inline-block;width:22px;height:22px;border-radius:50%;vertical-align:middle;border:1px solid #fff6;margin-right:6px}
.vert{background:#2E9E5B}.blanc{background:#fff}.rouge{background:#D63031;animation:cl 1s steps(2) infinite}.eteint{background:#555}
@keyframes cl{50%{opacity:.25}}
.etat{font-size:22px;font-weight:800;text-align:center;padding:6px}
.dist{flex:1;min-width:90px;text-align:center;border-radius:8px;padding:8px 4px;background:#141a25}
.dist b{display:block;font-size:20px}
.d-proche{background:#5a1f1f}.d-moyen{background:#5a461f}.d-loin{background:#1f4a30}
.verdict{margin-top:8px;padding:8px 10px;border-radius:8px;font-weight:700;font-size:14px}
canvas{width:100%;height:200px;background:#0b1017;border:1px solid #2a3344;border-radius:8px;display:block}
.attq{border:2px solid transparent}
.attq.encours{border-color:#ff5a5a;box-shadow:0 0 12px #ff5a5a55}
.attq h3{margin:0 0 4px;font-size:15px}
.attq p{margin:2px 0 8px;font-size:12.5px;color:#aab3c5}
.attq .effet{color:#ffd27a}
button{font-size:15px;font-weight:600;padding:12px 14px;margin:3px 4px 3px 0;border:0;border-radius:9px;color:#fff;cursor:pointer}
button:active{transform:scale(.97)}
.bt-r{background:#D63031}.bt-b{background:#8a8f99}.bt-v{background:#2E9E5B}.bt-f{background:#8e44ad}
.stop{display:block;width:100%;font-size:18px;padding:16px;background:#444c5c;margin-top:10px}
.stop.actif{background:#c0392b}
.perime{opacity:.35;filter:grayscale(1)}
.petit{font-size:11.5px;color:#8a93a6}
</style></head><body>
<h1>&#9760; ESPION DU BUS CAN</h1>
<div id=bLien class="bandeau b-av">Connexion à l'ESP…</div>
<div id=bCan class="bandeau b-av">CAN de l'espion : …</div>

<h2>1. Ce que l'espion voit <span id=perime class=petit></span></h2>
<p class=expl>L'espion lit les trames qui circulent en clair sur le bus CAN du robot : il connaît son état sans aucun accès autorisé (perte de <b>confidentialité</b>).</p>
<div id=vol>
 <div class=carte><div class=petit style="text-align:center">État réel du robot (d'après les ordres de la CFM)</div><div class=etat id=etat>—</div>
  <div class=ligne>
   <div class=case><small>Ordre réel de la CFM (trame 0x080 du robot)</small><span class=pastille id=pCmd></span><b id=tCmd>—</b></div>
   <div class=case><small>Couleur affichée par le gyrophare (trame 0x021)</small><span class=pastille id=pAff></span><b id=tAff>—</b></div>
  </div>
  <div class=verdict id=verdict></div>
 </div>
 <div class=carte><div class=petit>Distances mesurées par les capteurs ultrasons (trame 0x150)</div>
  <div class=ligne style="margin-top:6px">
   <div class=dist id=dG><small>Gauche</small><b>—</b></div>
   <div class=dist id=dA><small>Avant</small><b>—</b></div>
   <div class=dist id=dD><small>Droite</small><b>—</b></div>
  </div>
 </div>
 <div class=carte><div class=petit>Trajet du robot reconstitué (trame 0x110) — <span id=pos>…</span></div><canvas id=cv></canvas></div>
</div>
<div class=carte><div class=petit>Trafic du robot capté : <b id=trafic>—</b></div></div>

<h2>2. Attaques</h2>
<p class=expl>Un seul bouton à la fois. L'attaque en cours est encadrée en rouge. « STOP » arrête tout et l'espion redevient invisible.</p>
<div class="carte attq" id=aSpoof>
 <h3>&#127912; Usurpation : fausse couleur du gyrophare</h3>
 <p>L'espion envoie de fausses trames 0x080, comme s'il était la CFM. Le gyrophare croit l'attaquant (atteinte à l'<b>intégrité</b>).</p>
 <p class=effet>Effet attendu : la couleur affichée ne correspond plus à l'ordre réel de la CFM.</p>
 <button class=bt-r onclick="a('rouge')">ROUGE : fausse alarme</button>
 <button class=bt-b onclick="a('blanc')">BLANC : faux « en mouvement »</button>
 <button class=bt-v onclick="a('vert')">VERT : cacher une alarme</button>
</div>
<div class="carte attq" id=aFou>
 <h3>&#127744; Robot fou : fausses distances + gyrophare fou</h3>
 <p>L'espion envoie 20 fois plus de fausses trames que le robot : « obstacle devant à 25 cm » (0x150) et des couleurs au hasard (0x080). La CFM croit l'espion et commande mal ses moteurs (atteinte à l'<b>intégrité</b>, avec un effet <b>physique</b>).</p>
 <p class=effet>Effet attendu (robot en navigation auto) : il tourne sur place sans fin, le gyrophare clignote au hasard. Les distances affichées ici restent les VRAIES (celles de l'Arduino).</p>
 <p class=effet>&#9888; Au sol, espace dégagé. Pour arrêter le robot : STOP du dashboard ou bouton noir.</p>
 <button class=bt-f onclick="a('fou')">LANCER « ROBOT FOU »</button>
</div>
<div class="carte attq" id=aFlood>
 <h3>&#128165; Saturation totale (FLOOD / déni de service)</h3>
 <p>L'espion inonde le bus avec l'identifiant 0x000, le plus prioritaire : la CFM et l'Arduino ne peuvent plus parler (atteinte à la <b>disponibilité</b>).</p>
 <p class=effet>Résultat mesuré : AUCUN effet. Entre deux trames de l'espion, la CFM et l'Arduino glissent les leurs (le CAN résiste à ce flood).</p>
 <button class=bt-f onclick="a('flood')">LANCER LE FLOOD</button>
</div>
<div class="carte attq" id=aBrouil>
 <h3>&#9889; Brouillage électrique (vrai déni de service)</h3>
 <p>L'espion force sa ligne d'émission : le bus reste « occupé » en permanence, sans aucun trou. Plus personne ne peut parler (atteinte à la <b>disponibilité</b>). Arrêt automatique après 15 s.</p>
 <p class=effet>Effet attendu : gyrophare rouge (sécurité), plus de distances, la navigation s'arrête ; au STOP tout repart en ~1 s.</p>
 <button class=bt-r onclick="a('brouillage')">LANCER LE BROUILLAGE</button>
</div>
<button class=stop id=stop onclick="a('off')">&#9632; STOP — arrêter l'attaque</button>
<p class=petit id=inj>Trames envoyées par l'espion : 0</p>

<script>
var pts=[],lastOk=0,prevN=null,prevT=0;
function $(i){return document.getElementById(i)}
function a(t){fetch('/attack?type='+t).then(function(){maj()})}
function col(n){return n==='vert'||n==='blanc'||n==='rouge'?n:'eteint'}
function nomEtat(c){return c==='blanc'?'EN MOUVEMENT':c==='vert'?'À L\'ARRÊT':c==='rouge'?'ALARME':'inconnu'}
function dist(id,v){var e=$(id);e.className='dist '+(v>=200||v<3?'':v<20?'d-proche':v<35?'d-moyen':'d-loin');
 e.querySelector('b').textContent=(v>=200||v<3)?'rien':v+' cm'}
function draw(){var cv=$('cv');var W=cv.clientWidth,H=200;cv.width=W;cv.height=H;
 var g=cv.getContext('2d');g.clearRect(0,0,W,H);if(!pts.length)return;
 var xs=pts.map(function(p){return p.x}),ys=pts.map(function(p){return p.y});
 var x0=Math.min.apply(0,xs)-20,x1=Math.max.apply(0,xs)+20,y0=Math.min.apply(0,ys)-20,y1=Math.max.apply(0,ys)+20;
 var k=Math.min(W/Math.max(60,y1-y0),H/Math.max(60,x1-x0)),Xc=(x0+x1)/2,Yc=(y0+y1)/2;
 function P(x,y){return [W/2-(y-Yc)*k,H/2-(x-Xc)*k]}
 g.strokeStyle='#ff8a3d';g.lineWidth=2;g.beginPath();
 pts.forEach(function(p,i){var q=P(p.x,p.y);i?g.lineTo(q[0],q[1]):g.moveTo(q[0],q[1])});g.stroke();
 var l=pts[pts.length-1],q=P(l.x,l.y),th=l.cap*Math.PI/180,e=P(l.x+18*Math.cos(th),l.y+18*Math.sin(th));
 g.fillStyle='#ff5a5a';g.beginPath();g.arc(q[0],q[1],5,0,7);g.fill();
 g.strokeStyle='#ff5a5a';g.beginPath();g.moveTo(q[0],q[1]);g.lineTo(e[0],e[1]);g.stroke()}
setInterval(function(){if(Date.now()-lastOk>2000){
 $('bLien').className='bandeau b-ko';
 $('bLien').textContent='PAGE DÉCONNECTÉE de l\'ESP : vérifier le Wi-Fi « SNIFFER-ROBOT » et COUPER les données mobiles du téléphone';
 $('vol').className='perime';$('perime').textContent='(valeurs périmées)'}},1000);
function maj(){fetch('/data').then(function(r){return r.json()}).then(function(j){
 lastOk=Date.now();
 var vivant=j.age<1500;
 // trafic du robot (trames 0x080 + 0x150 par seconde)
 var n=j.ng+j.nu,now=Date.now();
 if(prevN!==null&&now>prevT){var r=Math.max(0,(n-prevN)*1000/(now-prevT));$('trafic').textContent=r.toFixed(0)+' trames/s'+(r<1?'  ← le robot ne parle plus':'')}
 prevN=n;prevT=now;
 $('bLien').className='bandeau '+(vivant?'b-ok':'b-ko');
 $('bLien').textContent=vivant?'● EN DIRECT : '+j.ng+' trames du robot captées':'● Aucune trame du robot depuis '+(j.age>99999?'le début':(j.age/1000).toFixed(1)+' s')+' (robot éteint, ou bus saturé par le FLOOD)';
 var mode=j.md==='ecoute'?'ÉCOUTE SILENCIEUSE (invisible sur le bus)':j.md==='normal'?'MODE NORMAL (en train d\'émettre)':'arrêté';
 var probl=j.st!=='actif'||j.te>=128||j.re>=128;
 $('bCan').className='bandeau '+(j.st!=='actif'?'b-ko':probl?'b-av':'b-ok');
 $('bCan').textContent='CAN de l\'espion : '+mode+' — état '+j.st+' — erreurs TX '+j.te+' / RX '+j.re;
 $('vol').className=vivant?'':'perime';$('perime').textContent=vivant?'':'(valeurs périmées : dernières captées)';
 $('etat').textContent=nomEtat(j.cmd);
 $('pCmd').className='pastille '+col(j.cmd);$('tCmd').textContent=j.cmd;
 $('pAff').className='pastille '+col(j.aff);$('tAff').textContent=j.aff;
 var v=$('verdict');
 if(!vivant){v.style.background='#2a2f3a';v.textContent='Pas de données récentes.'}
 else if(j.cmd!==j.aff){v.style.background='#5a1f1f';v.textContent='⚠ ATTAQUE RÉUSSIE : le gyrophare affiche « '+j.aff+' » alors que la CFM ordonne « '+j.cmd+' ».'}
 else{v.style.background='#123a24';v.textContent='Le gyrophare affiche bien l\'ordre de la CFM.'}
 dist('dA',j.u[0]);dist('dG',j.u[3]);dist('dD',j.u[4]);
 $('pos').textContent='x='+j.x+' cm  y='+j.y+' cm  cap='+j.cap+'°';
 if(vivant){var l=pts[pts.length-1];if(!l||Math.abs(l.x-j.x)+Math.abs(l.y-j.y)>=1){pts.push({x:j.x,y:j.y,cap:j.cap});if(pts.length>1500)pts.shift()}}
 draw();
 // attaque en cours
 $('aSpoof').className='carte attq'+(j.att==='rouge'||j.att==='blanc'||j.att==='vert'?' encours':'');
 $('aFlood').className='carte attq'+(j.att==='FLOOD'?' encours':'');
 $('aFou').className='carte attq'+(j.att==='ROBOT FOU'?' encours':'');
 $('aBrouil').className='carte attq'+(j.att==='BROUILLAGE'?' encours':'');
 $('stop').className='stop'+(j.att!=='off'?' actif':'');
 $('stop').textContent=j.att==='off'?'■ Aucune attaque en cours (espion invisible)':'■ STOP — arrêter l\'attaque « '+j.att+' »';
 $('inj').textContent='Trames envoyées par l\'espion : '+j.ni;
}).catch(function(){})}
setInterval(maj,500);maj();window.addEventListener('resize',draw);
</script></body></html>)HTML";
