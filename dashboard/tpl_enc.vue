<template>
  <div class="enc">
    <div class="enc-c"><div class="enc-l">Roue gauche</div><div class="enc-v">{{ fmt(d.rpm_l) }} <small>tr/min</small></div><div class="enc-n">{{ d.enc_l !== undefined ? d.enc_l : '—' }} impulsions</div></div>
    <div class="enc-c"><div class="enc-l">Roue droite</div><div class="enc-v">{{ fmt(d.rpm_r) }} <small>tr/min</small></div><div class="enc-n">{{ d.enc_r !== undefined ? d.enc_r : '—' }} impulsions</div></div>
  </div>
</template>

<script>
export default {
  computed: { d () { return (this.msg && this.msg.payload) || {} } },
  methods: { fmt (v) { return (typeof v === 'number') ? v.toFixed(0) : '—' } }
}
</script>

<style>
/* [30/11/2026] classes préfixées « enc- » : le style des ui-template est GLOBAL (scoped ignoré) et la
   classe .l du bloc Trajectoire (width 22px, height 0) écrasait le titre « Roue gauche / droite ». */
.enc { display: flex; gap: 10px; }
.enc .enc-c { flex: 1; min-width: 0; background: #F3F6FB; border-radius: 8px; padding: 8px 10px; }
.enc .enc-l { font-size: 13px; color: #5C677D; }
.enc .enc-v { font-size: 24px; font-weight: 700; color: #14213D; }
.enc .enc-v small { font-size: 13px; font-weight: 400; color: #5C677D; }
.enc .enc-n { font-size: 13px; color: #1F2A44; }
</style>
