<template>
  <div class="badge" :class="d.online ? 'on' : 'off'">{{ d.online ? 'Robot connecté' : 'Robot déconnecté' }}</div>
  <table class="etat">
    <tr><td>Mode</td><td><b>{{ modeLabel }}</b></td></tr>
    <tr><td>Batterie</td><td>{{ fmt(d.bat, 2) }} V</td></tr>
    <tr><td>Signal Wi-Fi</td><td>{{ d.rssi !== undefined ? d.rssi + ' dBm' : '—' }}</td></tr>
    <tr><td>MPU6050</td><td :class="d.imu_ok ? 'okt' : 'kot'">{{ d.imu_ok === undefined ? '—' : (d.imu_ok ? 'OK' : 'non détecté') }}</td></tr>
    <tr><td>Température IMU</td><td>{{ fmt(d.temp, 1) }} °C</td></tr>
    <tr><td>Messages reçus (n°)</td><td>{{ d.seq !== undefined ? d.seq : '—' }}</td></tr>
    <tr><td>Commandes acceptées / rejetées</td><td>{{ d.cmd_ok !== undefined ? d.cmd_ok : '—' }} / {{ d.cmd_rej !== undefined ? d.cmd_rej : '—' }}</td></tr>
    <tr><td>Erreurs I²C</td><td>{{ d.imu_err !== undefined ? d.imu_err : '—' }}</td></tr>
  </table>
</template>

<script>
export default {
  computed: {
    d () { return (this.msg && this.msg.payload) || {} },
    modeLabel () { return { stop: 'Arrêt', manual: 'Manuel', line: 'Suivi de ligne', path: 'Parcours', auto: 'Navigation auto' }[this.d.mode] || '—' }
  },
  methods: {
    fmt (v, n) { return (typeof v === 'number') ? v.toFixed(n) : '—' }
  }
}
</script>

<style scoped>
.badge { text-align: center; padding: 8px; border-radius: 6px; font-weight: 700; margin-bottom: 8px; }
.on { background: #DCFCE7; color: #166534; }
.off { background: #FDE8E8; color: #9B1C1C; }
.etat { width: 100%; border-collapse: collapse; font-size: 14px; }
.etat td { padding: 5px 4px; border-bottom: 1px solid #E5E7EB; }
.etat td:last-child { text-align: right; }
.okt { color: #15803D; font-weight: 700; }
.kot { color: #C2410C; font-weight: 700; }
</style>