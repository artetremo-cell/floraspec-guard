// Webseite der Kamera (wird unter / ausgeliefert)
#pragma once
const char SEITE[] PROGMEM = R"HTML(<!DOCTYPE html>
<html lang="de"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>FloraSpec Kamera</title>
<style>
body{font-family:system-ui,sans-serif;margin:0;background:#10141a;color:#e8ecef}
header{background:#18222b;padding:10px 14px;display:flex;flex-wrap:wrap;gap:8px;align-items:center}
h1{font-size:20px;margin:0;color:#5fd07a;flex:1}
main{padding:12px;max-width:900px;margin:auto}
.k{background:#1b242d;border-radius:10px;padding:12px;margin-bottom:12px}
h2{font-size:16px;margin:0 0 8px;color:#9fb0bd}
button,a.b{background:#2c3a47;color:#e8ecef;border:0;border-radius:8px;padding:8px 12px;font-size:14px;text-decoration:none;cursor:pointer;display:inline-block}
button.g,a.g{background:#2e8b57}
img{max-width:100%;border-radius:8px;display:block}
table{width:100%;border-collapse:collapse}td{padding:6px 4px;border-top:1px solid #26313b}
.d{color:#8a9aa6;font-size:13px}.fl{display:flex;flex-wrap:wrap;gap:6px}
.fl a{font-size:13px;color:#7fc4ff}
</style></head><body>
<header><h1>FloraSpec Kamera</h1><span id="wach" class="d"></span>
<button onclick="befehl({typ:'wach_bleiben',minuten:30})">30 min wach</button>
<button onclick="befehl({typ:'schlafen'})">Schlafen</button></header>
<main>
<div class="k"><h2>Live-Bild</h2><img id="live" alt="Live-Bild"><p class="fl">
<button onclick="neu()">Neues Bild</button><a class="b" href="/api/foto" target="_blank">Volle Auflösung</a>
<button onclick="befehl({typ:'foto'}).then(lade)">Foto speichern</button></p></div>
<div class="k"><h2>Tage</h2><p class="d">ZIP = alle Fotos des Tages + Messwerte (messwerte.csv) in einer Datei.</p>
<table id="tage"><tr><td class="d">lade …</td></tr></table></div>
<div class="k"><h2>Gerät</h2><div id="info" class="d"></div></div>
</main>
<script>
function neu(){document.getElementById('live').src='/api/vorschau?t='+Date.now()}
function befehl(b){return fetch('/api/befehl',{method:'POST',body:JSON.stringify(b)}).then(r=>r.text()).then(t=>{alert(t);status()})}
function datum(t){return t.slice(8,10)+'.'+t.slice(5,7)+'.'+t.slice(0,4)}
function status(){fetch('/api/status').then(r=>r.json()).then(d=>{
 document.getElementById('wach').textContent=d.wach_noch_s!=null?'wach noch '+Math.ceil(d.wach_noch_s/60)+' min':'';
 document.getElementById('info').innerHTML='Version '+d.version+' · '+d.id+' · '+d.ip+' ('+d.rssi+' dBm)<br>Fotos seit Start: '+d.fotos+
 ', Fehler: '+d.foto_fehler+'<br>SD: '+(d.sd_ok?d.sd_belegt_mb+' von '+d.sd_mb+' MB ('+d.sd_prozent+' %)':'fehlt')+
 '<br>Letztes Foto: '+(d.letztes_foto||'–')+'<br>Kopf: '+d.kopf+', letzte Meldung: '+d.letzte_meldung})}
function lade(){fetch('/api/tage').then(r=>r.json()).then(t=>{
 let h='';for(const x of t){h+='<tr><td>'+datum(x.tag)+'</td><td class="fl">'+
 (x.fotos_ordner||x.messwerte?'<a class="b g" href="/zip?tag='+x.tag+'">ZIP</a>':'')+
 (x.messwerte?'<a class="b" href="/csv?tag='+x.tag+'">Messwerte</a>':'')+
 (x.fotos_ordner?'<button onclick="fotos(\''+x.tag+'\',this)">Fotos</button>':'')+
 '</td></tr><tr><td colspan="2" class="fl" id="f'+x.tag+'"></td></tr>'}
 document.getElementById('tage').innerHTML=h||'<tr><td class="d">noch nichts gespeichert</td></tr>'})}
function fotos(tag,b){const z=document.getElementById('f'+tag);if(z.innerHTML){z.innerHTML='';return}
 fetch('/api/fotos?tag='+tag).then(r=>r.json()).then(l=>{l.sort((a,b)=>a.name<b.name?-1:1);
 z.innerHTML=l.map(f=>'<a href="/datei?n=/fotos/'+tag+'/'+f.name+'" target="_blank">'+f.name.slice(0,5).replace('-',':')+'</a>').join(' ')||'keine'})}
neu();status();lade();setInterval(status,30000);
</script></body></html>)HTML";
