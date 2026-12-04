<template>
  <div class="carte">
    <div class="haut">
      <div class="gyro">
        <span class="pastille" :class="'c-'+gyroCss"></span>
        <span>Gyrophare : <b>{{ gyroTxt }}</b></span>
      </div>
    </div>
    <!-- [NOUVEAU ROBOT 30/11/2026] 3 capteurs : obstacle ou libre (seuil = celui de la navigation auto) -->
    <div class="obst">
      <div v-for="c in capteurs3" :key="c.i" class="tuile" :class="etat(c.i)">
        <div class="nom">{{ c.nom }} <small>(&lt; {{ c.seuil }} cm)</small></div>
        <div class="verdict">{{ verdict(c.i) }}</div>
        <div class="dist">{{ !ultraOk ? 'CAN : pas de mesure' : (ultra[c.i] >= 200 ? 'rien à portée' : ultra[c.i] + ' cm') }}</div>
      </div>
    </div>
    <canvas ref="cv" height="420"></canvas>
    <div class="legende">
      <span><i class="l reel"></i>chemin</span>
      <span><i class="p mur"></i>murs (ultrasons)</span>
      <span><i class="p depart"></i>départ</span>
      <span><i class="p robot"></i>robot</span>
      <span class="n">{{ murs.length }} points de mur</span>
    </div>
  </div>
</template>

<script>
export default {
  data () {
    return {
      pts: [], murs: [], depart: null,
      pose: { x: 0, y: 0, th: 0 },
      ultra: [255, 255, 255, 255, 255],
      gyro: 'inconnu',
      capteurs: ['avant', 'av-g', 'av-d', 'gauche', 'droite'],
      angles: [0, 45, -45, 90, -90],
      // [NOUVEAU ROBOT] seuls avant (0), gauche (3), droite (4) existent ; av-g / av-d valent toujours 255
      // seuils = ceux de pasAuto() dans le firmware de la CFM : SEUIL 35 devant, COTE_SEUIL 20 sur les côtés
      capteurs3: [{ nom: 'Avant', i: 0, seuil: 35 }, { nom: 'Gauche', i: 3, seuil: 20 }, { nom: 'Droite', i: 4, seuil: 20 }],
      ultraOk: false
    }
  },
  computed: {
    gyroTxt () { return this.gyro || 'inconnu' },
    gyroCss () {
      if (this.gyro === 'vert') return 'vert'
      if (this.gyro === 'blanc') return 'blanc'
      if (this.gyro === 'rouge') return 'rouge'
      return 'gris'
    }
  },
  watch: {
    msg (m) {
      if (!m) return
      if (m.payload === 'reset' || m.topic === 'reset') { this.pts = []; this.murs = []; this.depart = null; this.dessiner(); return }
      const d = m.payload
      if (!d || typeof d.x !== 'number') return
      this.pose = { x: d.x, y: d.y, th: d.th || 0 }
      if (Array.isArray(d.ultra)) this.ultra = d.ultra
      if (typeof d.ultra_ok === 'boolean') this.ultraOk = d.ultra_ok
      if (typeof d.gyro === 'string') this.gyro = d.gyro
      if (!this.depart) this.depart = { x: d.x, y: d.y }
      const der = this.pts[this.pts.length - 1]
      if (!der || Math.hypot(d.x - der.x, d.y - der.y) >= 0.5) {
        this.pts.push({ x: d.x, y: d.y })
        if (this.pts.length > 4000) this.pts.shift()
      }
      // murs : un point d'obstacle par capteur qui voit quelque chose (< 200 cm)
      const th = (d.th || 0) * Math.PI / 180
      for (let i = 0; i < 5; i++) {
        const dist = this.ultra[i]
        if (dist < 3 || dist >= 200) continue
        const a = th + this.angles[i] * Math.PI / 180
        const wx = d.x + dist * Math.cos(a)
        const wy = d.y + dist * Math.sin(a)
        this.murs.push({ x: wx, y: wy })
        if (this.murs.length > 5000) this.murs.shift()
      }
      this.dessiner()
    }
  },
  mounted () {
    this._r = () => this.dessiner()
    window.addEventListener('resize', this._r)
    this.$nextTick(() => this.dessiner())
  },
  unmounted () { window.removeEventListener('resize', this._r) },
  methods: {
    niveau (v) { if (v >= 200) return 'loin'; if (v >= 40) return 'moyen'; return 'proche' },
    // [NOUVEAU ROBOT] 0..2 cm = parasite (le firmware les ignore aussi)
    obstacle (i) {
      const c = this.capteurs3.find(x => x.i === i)
      const v = this.ultra[i]
      return v >= 3 && v < (c ? c.seuil : 35)
    },
    etat (i) { if (!this.ultraOk) return 'nd'; return this.obstacle(i) ? 'oui' : 'non' },
    verdict (i) { if (!this.ultraOk) return '?'; return this.obstacle(i) ? 'OBSTACLE' : 'libre' },
    f (v, n = 0) { return typeof v === 'number' ? v.toFixed(n) : '—' },
    dessiner () {
      const cv = this.$refs.cv
      if (!cv) return
      const W = cv.parentElement.clientWidth || 600, H = 420
      if (cv.width !== W) cv.width = W
      const g = cv.getContext('2d')
      g.clearRect(0, 0, W, H)
      // limites du monde (cm)
      const xs = [this.pose.x], ys = [this.pose.y]
      this.pts.forEach(p => { xs.push(p.x); ys.push(p.y) })
      this.murs.forEach(p => { xs.push(p.x); ys.push(p.y) })
      if (this.depart) { xs.push(this.depart.x); ys.push(this.depart.y) }
      let x0 = Math.min(...xs), x1 = Math.max(...xs), y0 = Math.min(...ys), y1 = Math.max(...ys)
      const marge = 20
      x0 -= marge; x1 += marge; y0 -= marge; y1 += marge
      const spanX = Math.max(60, x1 - x0), spanY = Math.max(60, y1 - y0)
      const k = Math.min(W / spanY, H / spanX)   // y->horizontal, x->vertical
      const Xc = (x0 + x1) / 2, Yc = (y0 + y1) / 2
      // monde (x avant, y gauche) -> écran : x vers le haut, y vers la gauche
      const P = (X, Y) => [W / 2 - (Y - Yc) * k, H / 2 - (X - Xc) * k]
      // grille légère tous les 50 cm
      g.strokeStyle = '#eef0f4'; g.lineWidth = 1
      for (let v = Math.ceil(x0 / 50) * 50; v <= x1; v += 50) { const [, py] = P(v, Yc); g.beginPath(); g.moveTo(0, py); g.lineTo(W, py); g.stroke() }
      for (let v = Math.ceil(y0 / 50) * 50; v <= y1; v += 50) { const [px] = P(Xc, v); g.beginPath(); g.moveTo(px, 0); g.lineTo(px, H); g.stroke() }
      // murs
      g.fillStyle = '#1B2A49'
      this.murs.forEach(p => { const [px, py] = P(p.x, p.y); g.fillRect(px - 1.6, py - 1.6, 3.2, 3.2) })
      // chemin
      if (this.pts.length > 1) {
        g.strokeStyle = '#D9622B'; g.lineWidth = 2; g.beginPath()
        this.pts.forEach((p, i) => { const [px, py] = P(p.x, p.y); i ? g.lineTo(px, py) : g.moveTo(px, py) }); g.stroke()
      }
      // départ
      if (this.depart) { const [px, py] = P(this.depart.x, this.depart.y); g.fillStyle = '#2E9E5B'; g.beginPath(); g.arc(px, py, 5, 0, 7); g.fill() }
      // robot + cap
      const [rx, ry] = P(this.pose.x, this.pose.y)
      g.fillStyle = '#D63031'; g.beginPath(); g.arc(rx, ry, 6, 0, 7); g.fill()
      const th = (this.pose.th || 0) * Math.PI / 180
      const nx = this.pose.x + 18 * Math.cos(th), ny = this.pose.y + 18 * Math.sin(th)
      const [ex, ey] = P(nx, ny)
      g.strokeStyle = '#D63031'; g.lineWidth = 2.5; g.beginPath(); g.moveTo(rx, ry); g.lineTo(ex, ey); g.stroke()
    }
  }
}
</script>

<style>
.carte { font-family: system-ui, sans-serif; }
.carte .haut { display: flex; flex-wrap: wrap; align-items: center; gap: 10px 18px; margin-bottom: 6px; }
.carte .gyro { display: flex; align-items: center; gap: 7px; font-size: 14px; }
.carte .pastille { width: 16px; height: 16px; border-radius: 50%; display: inline-block; border: 1px solid #0003; }
.carte .c-vert { background: #2E9E5B; }
.carte .c-blanc { background: #fff; }
.carte .c-rouge { background: #D63031; animation: cl 1s steps(2) infinite; }
.carte .c-gris { background: #b0b6c0; }
@keyframes cl { 50% { opacity: .25; } }
.carte .dists { display: flex; flex-wrap: wrap; gap: 6px; }
.carte .chip { font-size: 12px; padding: 2px 8px; border-radius: 12px; background: #eef0f4; }
.carte .chip.proche { background: #FBE7E7; color: #D63031; }
.carte .chip.moyen { background: #FDEFD9; color: #B26A00; }
.carte .chip.loin { background: #E5F4EA; color: #2E7D46; }
.carte .obst { display: grid; grid-template-columns: repeat(3, 1fr); gap: 8px; margin-bottom: 8px; }
.carte .tuile { border-radius: 8px; padding: 8px 10px; text-align: center; border: 2px solid transparent; }
.carte .tuile .nom { font-size: 13px; color: #5C677D; }
.carte .tuile .verdict { font-size: 20px; font-weight: 700; letter-spacing: .5px; }
.carte .tuile .dist { font-size: 12px; }
.carte .tuile.non { background: #E5F4EA; color: #2E7D46; }
.carte .tuile.oui { background: #FBE7E7; color: #D63031; border-color: #D63031; }
.carte .tuile.nd { background: #eef0f4; color: #8a93a3; }
.carte canvas { width: 100%; background: #fafbfc; border: 1px solid #e3e6ec; border-radius: 6px; display: block; }
.carte .legende { display: flex; flex-wrap: wrap; gap: 12px; font-size: 12px; color: #5C677D; margin-top: 6px; }
.carte .legende i { display: inline-block; vertical-align: middle; margin-right: 4px; }
.carte .legende .l { width: 16px; height: 0; border-top: 3px solid; }
.carte .legende .reel { border-color: #D9622B; }
.carte .legende .p { width: 9px; height: 9px; border-radius: 50%; }
.carte .legende .mur { background: #1B2A49; border-radius: 1px; }
.carte .legende .depart { background: #2E9E5B; }
.carte .legende .robot { background: #D63031; }
.carte .legende .n { margin-left: auto; }
</style>
