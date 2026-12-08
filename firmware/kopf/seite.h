// Webseite des Kopfes (http://192.168.4.1/ im FloraSpec-Netz) – aufgebaut wie das Display
#pragma once
const char SEITE[] PROGMEM = R"HTML(<!DOCTYPE html>
<html lang="de"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>FloraSpec Guard</title>
<style>
:root{--hg:#080808;--k:#181c18;--t:#fff;--g:#808080;--gr:#28d048;--ge:#f8cc00;--rot:#e81c20;--bl:#38a8f8}
*{box-sizing:border-box}body{font-family:"DejaVu Sans",Verdana,sans-serif;margin:0;background:var(--hg);color:var(--t)}
.w{max-width:760px;margin:auto;padding:8px}
.kz{display:flex;align-items:center;gap:12px;padding:6px 4px 10px}
.kz b{color:var(--gr);font-size:22px}.kz .st{color:var(--g);font-size:13px;flex:1}.kz .st.w{color:var(--ge)}.kz .uhr{font-weight:700;font-size:20px}
.r2{display:grid;grid-template-columns:1fr 1fr;gap:8px;margin-bottom:8px}
.k{background:var(--k);border-radius:10px;padding:10px 12px;margin-bottom:8px}
.l{color:var(--g);font-weight:700;font-size:15px}
.temp{font-size:44px;font-weight:700;line-height:1.1;margin-top:4px}.rf{color:var(--bl);font-size:19px;margin:2px 0 8px}
.vpd{border-radius:14px;color:#000;font-weight:700;text-align:center;padding:4px}
.boden{display:flex;align-items:center;gap:14px}.boden .z{font-size:26px;font-weight:700;min-width:80px}
.balken{flex:1;height:26px;border:2px solid var(--g);border-radius:7px;padding:2px}.balken div{height:100%;border-radius:5px;background:var(--bl)}
.status{border-radius:10px;padding:8px 12px;font-weight:700;font-size:15px;line-height:1.6;background:var(--k);margin-bottom:8px}.status.warn{background:var(--rot)}
.menue{display:grid;grid-template-columns:repeat(5,1fr);gap:6px;margin:10px 0}
button,a.b{background:var(--k);color:var(--t);border:0;border-radius:8px;padding:10px 8px;font:inherit;font-weight:700;font-size:15px;cursor:pointer;text-decoration:none;text-align:center;display:inline-block}
button.an{background:#2a4a2a}button.gr,a.gr{background:var(--gr);color:#000}button:disabled{color:#404040;background:var(--hg)}
.zeile{display:flex;justify-content:space-between;gap:10px;font-size:14px;padding:3px 0}.zeile span:first-child{color:var(--g)}
table{width:100%;border-collapse:collapse;font-size:15px}th{color:var(--g);font-weight:400;font-size:13px;text-align:left;border-bottom:1px solid #404040;padding:4px}
td{padding:4px}tr:nth-child(even) td{background:#101410}.bl{color:var(--bl)}.d{color:var(--g)}.nt{color:var(--ge);font-size:11px}
.nav{display:flex;align-items:center;gap:8px;margin-bottom:8px}.nav .tag{flex:1;text-align:center;font-weight:700;font-size:17px}
img{width:100%;border-radius:8px;display:block;background:#000}
.ein{display:flex;align-items:center;gap:6px;background:var(--k);border-radius:6px;padding:4px 6px;margin-bottom:4px}
.ein .n{flex:1;color:var(--g);font-size:14px}.ein .v{min-width:110px;text-align:center;font-weight:700}.ein .v.x{color:var(--ge)}.ein button{width:44px;padding:6px}
.view{display:none}.view.an{display:block}
input[type=text]{background:var(--hg);color:var(--t);border:1px solid var(--g);border-radius:6px;padding:8px;font:inherit;width:110px}
.prof{display:grid;grid-template-columns:repeat(3,1fr);gap:6px}.prof span{font-weight:400;font-size:12px}
label{margin-right:14px}
</style></head><body><div class="w">
<div class="kz"><b>FloraSpec</b><span class="st" id="st"></span><span class="uhr" id="uhr"></span></div>

<div class="view an" id="v-uebersicht">
 <div class="r2"><div class="k" id="f1"></div><div class="k" id="f2"></div></div>
 <div class="k boden" id="boden"></div>
 <div class="status" id="status">lade …</div>
</div>

<div class="view" id="v-verlauf">
 <div class="nav"><button id="tz" onclick="tagWechsel(1)">&lt;</button><span class="tag" id="tag">–</span><button id="tv" onclick="tagWechsel(-1)">&gt;</button></div>
 <div class="k"><table><thead><tr><th>Zeit</th><th id="h1t">F1 °C</th><th id="h1r">F1 %</th><th id="h2t">F2 °C</th><th id="h2r">F2 %</th><th id="hb">Boden</th></tr></thead><tbody id="tab"></tbody></table>
 <div class="nav" style="margin:8px 0 0"><button id="neuer" onclick="blatt(-1)">neuer</button><button id="aelter" onclick="blatt(1)">älter</button><span class="d" id="anz" style="flex:1"></span><a class="b gr" id="csv">CSV laden</a></div></div>
 <div class="k"><div class="l">Alle Tage herunterladen</div><div id="tage" class="d"></div></div>
</div>

<div class="view" id="v-kamera">
 <div class="k"><img id="bild" alt="noch kein Vorschaubild"><div class="d" id="bildzeit" style="margin-top:4px"></div></div>
 <div class="k" id="kinfo"></div>
 <div class="k" id="kknopf"></div>
 <div class="k"><div class="nav"><span class="l" style="flex:1">Bildeinstellungen</span><span id="euber" class="d"></span></div>
 <div id="einst"></div><button onclick="einstSetzen({standard:true})">Standard</button></div>
</div>

<div class="view" id="v-fuehler">
 <div class="k"><div class="l">Bodensensor kalibrieren (trocken / nass)</div><div id="bk" style="margin-top:6px">lade …</div></div>
 <div class="k"><div class="l">Namen der Fühler</div><div class="d" style="font-size:12px;margin:4px 0 6px">Damit man weiß, was sie messen – z. B. „oben“, „Topf links“. Leer = Standard.</div>
  <div class="ein"><span class="n">Luftfühler 1</span><input type="text" id="n0" maxlength="24" style="width:180px"></div>
  <div class="ein"><span class="n">Luftfühler 2</span><input type="text" id="n1" maxlength="24" style="width:180px"></div>
  <div class="ein"><span class="n">Bodenfeuchte</span><input type="text" id="n2" maxlength="24" style="width:180px"></div>
  <button class="gr" onclick="namenSpeichern()">Namen speichern</button> <span id="nmeld"></span></div>
 <div class="k"><div class="l">VPD-Profil (Ampel der VPD-Anzeige)</div><div class="prof" id="profile" style="margin-top:8px"></div>
  <div class="d" style="font-size:12px;margin-top:6px">Keimung bis Späte Blüte: Cannabis-Richtwerte (Blatt-VPD). Grün = Zielbereich, gelb = bis 0,2 kPa daneben, sonst rot.</div></div>
 <div class="k"><div class="l">Fühler-Kalibrierung – aktuelle Korrektur</div><div id="kkorr"></div></div>
 <div class="k"><div class="l">Neuer Punkt: Werte vom Referenzgerät</div><div id="kroh" class="d" style="margin:6px 0"></div>
  <div class="ein"><span class="n">Temperatur °C</span><input type="text" id="kt" inputmode="decimal" placeholder="z. B. 23,4"></div>
  <div class="ein"><span class="n">Luftfeuchte % rF</span><input type="text" id="kr" inputmode="decimal" placeholder="z. B. 58"></div>
  <div style="margin:8px 0"><label><input type="checkbox" id="kf1" checked> <span id="kl1">Fühler 1</span></label><label><input type="checkbox" id="kf2" checked> <span id="kl2">Fühler 2</span></label></div>
  <button class="gr" onclick="kalNeu()">Punkt speichern</button> <span id="kmeld"></span></div>
 <div class="k"><div class="l">Punkte (neueste oben)</div><table><thead><tr><th>Zeit</th><th>Ref °C</th><th>Ref %</th><th>roh Fühler 1 · 2</th><th></th></tr></thead><tbody id="kpunkte"></tbody></table></div>
</div>

<div class="view" id="v-netz"><div class="k" id="netz"></div>
 <div class="k"><div class="l">Netz-Passwort ändern</div><div id="npw" style="margin-top:6px"></div></div></div>

<div class="menue">
 <button class="an" onclick="zeige('uebersicht',this)">Übersicht</button><button onclick="zeige('verlauf',this)">Verlauf</button>
 <button onclick="zeige('kamera',this)">Kamera</button><button onclick="zeige('fuehler',this)">Fühler</button><button onclick="zeige('netz',this)">Netz</button>
</div>
</div>
<script>
const $=i=>document.getElementById(i);
function e(t){return String(t??'').replace(/[&<>"'`]/g,c=>'&#'+c.charCodeAt(0)+';')}
function ipOk(t){return /^\d{1,3}(\.\d{1,3}){3}$/.test(t||'')}
function zn(v){return isFinite(+v)?+v:0}
let S=null,tage=[],tagNr=0,zeilen=[],start=0,felder=[],werte={};
const JE=12;
function k(v,n){return v==null||v===''?'–':(+v).toFixed(n).replace('.',',')}
function vpdF(v){const p=S&&S.vpd_profil,g=p?p.gruen:[0.8,1.2],y=p?p.gelb:[0.4,1.6];return v<y[0]||v>y[1]?'var(--rot)':v<g[0]||v>g[1]?'var(--ge)':'var(--gr)'}
function dauer(s){return s<60?'gerade eben':s<3600?'vor '+Math.floor(s/60)+' min':s<86400?'vor '+Math.floor(s/3600)+' h '+Math.floor(s%3600/60)+' min':'vor '+Math.floor(s/86400)+' Tagen'}
function datum(t){return t.slice(8,10)+'.'+t.slice(5,7)+'.'+t.slice(0,4)}
function zeile(a,b){return '<div class="zeile"><span>'+a+'</span><span>'+b+'</span></div>'}
function zeige(v,b){document.querySelectorAll('.view').forEach(e=>e.classList.remove('an'));$('v-'+v).classList.add('an');
 document.querySelectorAll('.menue button').forEach(e=>e.classList.remove('an'));b.classList.add('an');
 if(v=='verlauf')tageLaden();if(v=='kamera')einstLaden();if(v=='fuehler')fuehlerLaden()}
function nm(i){return S&&S.namen?S.namen[i]:['Fühler 1','Fühler 2','Boden'][i]}
function fuehler(nr,o){const p=S&&S.vpd_profil&&S.vpd_profil.nr?S.vpd_profil.name:'';let h='<div class="l">'+e(nm(nr-1))+'<span style="float:right;font-weight:400;font-size:13px">'+p+'</span></div>';
 if(!o)return h+'<div class="temp d">–</div>';if(!o.ok)return h+'<div class="temp" style="color:var(--rot);font-size:28px">Fehler</div>';
 return h+'<div class="temp">'+k(o.temp_c,1)+'°</div><div class="rf">'+k(o.rf_prozent,1)+' % rF</div><div class="vpd" style="background:'+vpdF(o.vpd_blatt_kpa)+'">VPD '+k(o.vpd_blatt_kpa,2)+' kPa</div>'}
function status(){fetch('/api/status').then(r=>r.json()).then(d=>{S=d;
 if(d.kopf.zeit_ok)$('uhr').textContent=new Date(d.kopf.zeit*1000).toLocaleString('de-DE',{day:'2-digit',month:'2-digit',hour:'2-digit',minute:'2-digit'});
 const n=d.netz;$('st').textContent=!d.kopf.zeit_ok?'Uhrzeit fehlt':n.umzug?'Umzug ins Netz läuft':n.heim_verbunden?'Netz + Heimnetz':'FloraSpec-Netz';
 $('st').className='st'+(!d.kopf.zeit_ok||n.umzug?' w':'');
 const s=d.geraete.filter(g=>g.daten.geraet=='sensor').sort((a,b)=>a.gemeldet_vor_s-b.gemeldet_vor_s)[0];
 const c=d.geraete.find(g=>g.daten.geraet=='kamera');
 const dht=s?s.daten.dht||[]:[];$('f1').innerHTML=fuehler(1,dht[0]);$('f2').innerHTML=fuehler(2,dht[1]);
 const b=s?s.daten.boden:null;
 $('boden').innerHTML='<span class="l">'+e(nm(2))+'</span>'+(!b?'<span class="d">–</span>':b.angeschlossen===false?'<span class="z" style="font-size:18px;color:var(--ge)">Bodensensor fehlt</span>':b.kalibriert?'<span class="z">'+k(b.prozent,0)+' %</span><div class="balken"><div style="width:'+zn(b.prozent)+'%;background:'+(b.prozent<25?'var(--ge)':'var(--bl)')+'"></div></div>':
  '<span class="z" style="font-size:18px">'+zn(b.mv)+' mV</span><span style="color:var(--ge);font-size:13px">noch nicht kalibriert</span>');
 let z1,z2,w=false;
 if(!s)z1='Sensor: warte …';else if(s.warnung){z1='Sensor: seit '+Math.floor(s.gemeldet_vor_s/60)+' min still!';w=true}else z1='Sensor: '+dauer(s.gemeldet_vor_s)+(s.daten.gespeichert?' ('+zn(s.daten.gespeichert)+' nachgeliefert)':'');
 if(!c)z2='Kamera: noch keine Meldung';else{const x=c.daten;
  if(c.warnung){z2='Kamera: seit '+Math.floor(c.gemeldet_vor_s/60)+' min still!';w=true}
  else if(!x.sd_ok){z2='Kamera: SD-Karte fehlt!';w=true}else if(x.sd_prozent>=90){z2='Kamera: SD '+k(x.sd_prozent,0)+' % voll!';w=true}
  else z2='Kamera: '+dauer(c.gemeldet_vor_s)+', SD '+k(x.sd_prozent,0)+' %'}
 $('status').innerHTML=z1+'<br>'+z2;$('status').className='status'+(w?' warn':'');
 kamera(c);
 $('h1t').textContent=nm(0)+' °C';$('h1r').textContent=nm(0)+' %';$('h2t').textContent=nm(1)+' °C';$('h2r').textContent=nm(1)+' %';$('hb').textContent=nm(2);
 $('kl1').textContent=nm(0);$('kl2').textContent=nm(1);
 netzPw(d);
 $('netz').innerHTML='<div class="l">FloraSpec-Netz</div>'+zeile('WLAN',e(n.ssid)+' (Kanal '+e(n.kanal)+', '+e(n.teilnehmer)+' verbunden)')+zeile('Webseite','http://'+n.ip)+
  zeile('Heimnetz',e(n.heim_ssid||'keins')+' – '+({aus:'aus',uhrzeit:'nur Uhrzeit, 1x am Tag',dauerhaft:'dauerhaft'})[n.heim_modus]+(n.heim_verbunden?', verbunden':''))+
  zeile('Uhrzeit',d.kopf.zeit_ok?'gestellt über '+e(d.kopf.zeit_quelle||'?'):'fehlt')+zeile('System','FloraSpec Guard '+e(d.guard_version||''))+zeile('Kopf','Version '+e(d.kopf.version)+', läuft seit '+dauer(d.kopf.laufzeit_s).replace('vor ',''))+
  (d.kopf.sd_mb?zeile('SD-Karte Kopf',d.kopf.sd_belegt_mb+' von '+d.kopf.sd_mb+' MB'):'')+
  d.geraete.map(g=>zeile(e(g.id),'Version '+e(g.daten.version)+', '+e(g.daten.ip)+', '+zn(g.daten.rssi)+' dBm, alle '+zn(g.daten.intervall_min)+' min')).join('');
})}
function kamera(c){if(!c){$('kinfo').innerHTML='<span class="d">noch keine Meldung</span>';return}const x=c.daten;
 const neu='/api/vorschau?id='+encodeURIComponent(c.id)+'&r='+zn(x.runde);if($('bild').dataset.q!=neu){$('bild').dataset.q=neu;$('bild').src=neu}
 $('bildzeit').textContent='Vorschau vom letzten Foto ('+dauer(c.gemeldet_vor_s)+')';
 $('kinfo').innerHTML='<div class="l">Kamera</div>'+zeile('Gerät',e(c.id)+', Version '+e(x.version))+zeile('Letzte Meldung',dauer(c.gemeldet_vor_s))+
  zeile('Fotos',zn(x.fotos)+' seit Start, Fehler '+zn(x.foto_fehler))+zeile('Letztes Foto',e((x.letztes_foto||'–').replace('/fotos/','')))+
  zeile('SD-Karte',x.sd_ok?zn(x.sd_belegt_mb)+' von '+zn(x.sd_mb)+' MB ('+k(x.sd_prozent,1)+' %)':'fehlt!')+zeile('Signal',zn(x.rssi)+' dBm');
 const ip=ipOk(x.ip)?x.ip:'0.0.0.0';
 const heute=new Date(Date.now()).toISOString().slice(0,10);
 $('kknopf').innerHTML=c.wach_noch_s>0?'<div style="color:var(--gr);font-weight:700;margin-bottom:8px">wach noch '+Math.ceil(c.wach_noch_s/60)+' min</div><a class="b gr" href="http://'+ip+'/" target="_blank" rel="noopener">Kamera-Seite</a> <a class="b" href="http://'+ip+'/zip?tag='+heute+'">Heute als ZIP (Fotos + Messwerte)</a>':
  c.wartende_befehle&&!c.wach_noch_s?'<span style="color:var(--ge)">wird geweckt – spätestens in '+Math.max(1,Math.ceil(c.naechste_in_s/60))+' min</span>':
  '<button onclick="wecken(\''+e(c.id)+'\')">Kamera wecken</button> <span class="d">für Live-Bild und ZIP-Download (Fotos + Messwerte je Tag)</span>'}
function wecken(id){fetch('/api/wecken?id='+encodeURIComponent(id),{method:'POST'}).then(r=>r.text()).then(t=>{alert(t);status()})}
function einstLaden(){fetch('/api/kamera-einstellungen').then(r=>r.json()).then(d=>{felder=d.felder;werte=d.werte;
 $('euber').innerHTML=d.uebernommen?'<span style="color:var(--gr)">übernommen</span>':'<span style="color:var(--ge)">kommt bei der nächsten Meldung</span>';
 $('einst').innerHTML=felder.map(f=>{const v=werte[f.key];const t=f.texte?f.texte[v-f.min]:(v>0&&f.min<0?'+':'')+v;
  return '<div class="ein"><span class="n">'+f.name+'</span><button onclick="aendern(\''+f.key+'\',-1)">-</button><span class="v'+(v!=f.standard?' x':'')+'">'+t+'</span><button onclick="aendern(\''+f.key+'\',1)">+</button></div>'}).join('')})}
function aendern(key,r){const f=felder.find(x=>x.key==key);const v=Math.min(f.max,Math.max(f.min,werte[key]+r*f.schritt));if(v==werte[key])return;einstSetzen({[key]:v})}
function einstSetzen(o){fetch('/api/kamera-einstellungen',{method:'POST',body:JSON.stringify(o)}).then(einstLaden)}
function tageLaden(){fetch('/api/tage').then(r=>r.json()).then(t=>{tage=t.map(x=>x.tag);
 $('tage').innerHTML=t.map(x=>'<div class="zeile"><span>'+datum(x.tag)+' ('+Math.round(x.bytes/1024)+' KB)</span><a class="b" href="/api/verlauf?tag='+x.tag+'&dl=1">CSV</a></div>').join('')||'noch keine Messwerte';
 tagNr=Math.min(tagNr,Math.max(0,tage.length-1));tagOeffnen()})}
function tagWechsel(r){const n=tagNr+r;if(n<0||n>=tage.length)return;tagNr=n;tagOeffnen()}
function tagOeffnen(){$('tz').disabled=tagNr+1>=tage.length;$('tv').disabled=tagNr<=0;
 if(!tage.length){$('tag').textContent='Noch keine Daten';$('tab').innerHTML='';return}
 const t=tage[tagNr];$('tag').textContent=datum(t);$('csv').href='/api/verlauf?tag='+t+'&dl=1';
 fetch('/api/verlauf?tag='+t).then(r=>r.text()).then(c=>{zeilen=c.split('\n').slice(1).filter(z=>z.includes(';sensor')).map(z=>z.split(';'));
  zeilen.sort((a,b)=>a[0]<b[0]?1:-1);start=0;tabelle()})}
function blatt(r){const n=start+r*JE;if(n<0||n>=zeilen.length)return;start=n;tabelle()}
function tabelle(){$('tab').innerHTML=zeilen.slice(start,start+JE).map(z=>'<tr><td class="d">'+e(z[0].slice(11,16))+((z[13]=='nachtrag'||z[12]=='nachtrag')?' <span class="nt">nachgeliefert</span>':'')+'</td><td>'+k(z[2],1)+'</td><td class="bl">'+k(z[3],1)+
 '</td><td>'+k(z[6],1)+'</td><td class="bl">'+k(z[7],1)+'</td><td>'+(z[11]?k(z[11],1)+' %':z[10]&&z[10]!='-1'?e(z[10])+' mV':'–')+'</td></tr>').join('');
 $('anz').textContent=zeilen.length?(start+1)+'–'+Math.min(start+JE,zeilen.length)+' von '+zeilen.length:'keine Einträge';
 $('neuer').disabled=start<=0;$('aelter').disabled=start+JE>=zeilen.length}
function zeitK(z){return z?new Date(z*1000).toLocaleString('de-DE',{day:'2-digit',month:'2-digit',hour:'2-digit',minute:'2-digit'}):'ohne Zeit'}
function fuehlerLaden(){bodenLaden();if(S&&S.namen&&document.activeElement.tagName!='INPUT')[0,1,2].forEach(i=>$('n'+i).value=['Fühler 1','Fühler 2','Boden'][i]==S.namen[i]?'':S.namen[i]);
 fetch('/api/kalibrierung').then(r=>r.json()).then(d=>{
 $('profile').innerHTML=d.profile.map((p,i)=>'<button class="'+(i==d.profil?'gr':'')+'" onclick="profil('+i+')">'+p.name+'<br><span>'+k(p.gruen[0],1)+'–'+k(p.gruen[1],1)+' kPa'+(p.t?'<br>'+p.t[0]+'–'+p.t[1]+' °C, '+p.rf[0]+'–'+p.rf[1]+' %':'<br>für alle Pflanzen')+'</span></button>').join('');
 $('kkorr').innerHTML='<table><tr><th></th><th>Temperatur</th><th>Luftfeuchte</th></tr>'+[0,1].map(i=>'<tr><td class="d">'+e(nm(i))+'</td><td>'+e(d.text[i][0])+'</td><td>'+e(d.text[i][1])+'</td></tr>').join('')+'</table><div class="d" style="font-size:12px;margin-top:6px">1 Punkt = Versatz, ab 2 Punkten Ausgleichsgerade (Steigung 0,8–1,2); Zahl in Klammern = Punkte.</div>';
 $('kroh').textContent='Fühler jetzt (roh): '+d.roh.map((o,i)=>(i+1)+': '+(o?k(o[0],1)+' °C, '+k(o[1],1)+' %':'kein Wert')).join(' · ')+(d.alter_s!=null?' – gemessen '+dauer(d.alter_s):'');
 $('kpunkte').innerHTML=d.punkte.map((p,i)=>[p,i]).reverse().map(([p,i])=>'<tr><td class="d">'+zeitK(p.z)+'</td><td>'+k(p.t,1)+'</td><td class="bl">'+k(p.r,1)+'</td><td>'+p.f.map(f=>f?k(f[0],1)+' / '+k(f[1],1):'–').join(' · ')+'</td><td><button onclick="kalWeg('+i+')">löschen</button></td></tr>').join('')||'<tr><td class="d" colspan="5">noch keine Punkte</td></tr>'})}
let bkT=null;
function bodenLaden(){fetch('/api/boden').then(r=>r.json()).then(bodenZeigen)}
function bodenAktion(a){if(a=='loeschen'&&!confirm('Kalibrierung des Bodensensors löschen?'))return;
 fetch('/api/boden?aktion='+a,{method:'POST'}).then(r=>r.ok?r.json().then(bodenZeigen):r.text().then(t=>{alert(t);bodenLaden()}))}
function bodenZeigen(b){const sch=b.schritt,K=(t,a,c)=>'<button class="'+(c||'')+'" onclick="bodenAktion(\''+a+'\')">'+t+'</button> ';
 let h=zeile('Sensor',b.sensor?e(b.sensor)+(b.wach?' – <span style="color:var(--gr)">wach</span>':b.ueberfaellig?' – <span style="color:var(--rot)">meldet sich nicht (seit '+Math.floor(zn(b.alter_s)/60)+' min) – Strom/WLAN?</span>':' – schläft'+(b.wird_geweckt?', wird geweckt (spätestens in '+Math.max(1,Math.ceil(zn(b.naechste_meldung_s)/60))+' min)':'')):'noch keiner gemeldet')+
  zeile('Wert jetzt',b.angeschlossen===false?'<span style="color:var(--ge)">Bodensensor fehlt</span>':b.mv!=null?zn(b.mv)+' mV':'–')+
  zeile('Kalibrierung',b.kalibriert?'trocken '+zn(b.trocken_mv)+' mV, nass '+zn(b.nass_mv)+' mV':'keine');
 const T={start:'',wecken:'Sensor wird geweckt – er hört den Weckruf bei seiner nächsten Meldung (alle 10 min).',
  trocken:'<b style="color:var(--gr)">Schritt 1 von 2 – trocken:</b> Sensor aus der Erde ziehen, sauber und trocken abwischen, frei in die Luft halten, dann messen.',
  trocken_misst:'Messe trocken … bitte ruhig halten (bis 20 s).',
  nass:'<b style="color:var(--gr)">Schritt 2 von 2 – nass:</b> trocken = '+zn(b.neu_trocken_mv)+' mV gespeichert. Sensor bis zur Linie ins Wasser stellen (Elektronik oben bleibt trocken!), Wert ruhig? Dann messen.',
  nass_misst:'Messe nass … bitte ruhig halten (bis 20 s).',
  fertig:'<b style="color:var(--gr)">Fertig:</b> trocken '+zn(b.neu_trocken_mv)+' mV, nass '+zn(b.neu_nass_mv)+' mV. '+e(b.bewertung||'')+'<br>Sensor wieder in die Erde stecken.'}[sch];
 if(T)h+='<div style="margin:8px 0">'+T+'</div>';
 if(b.fehler)h+='<div style="color:var(--rot);margin:6px 0">'+e(b.fehler)+'</div>';
 if(b.meldung&&sch=='start')h+='<div style="color:var(--ge);margin:6px 0">'+e(b.meldung)+'</div>';
 h+='<div style="margin-top:8px">'+(sch=='start'?K('Kalibrierung starten','starten','gr')+K('Kalibrierung löschen','loeschen'):
  sch=='trocken'?K('Trocken messen','trocken','gr')+K('Abbrechen','abbrechen'):sch=='nass'?K('Nass messen','nass','gr')+K('Abbrechen','abbrechen'):
  sch=='fertig'?K('Fertig','fertig','gr')+K('Nochmal','starten'):K('Abbrechen','abbrechen'))+'</div>';
 $('bk').innerHTML=h;
 clearTimeout(bkT);if(sch!='start'&&$('v-fuehler').classList.contains('an'))bkT=setTimeout(bodenLaden,3000)}
function namenSpeichern(){fetch('/api/namen',{method:'POST',body:JSON.stringify({namen:[0,1,2].map(i=>$('n'+i).value)})}).then(r=>r.text().then(t=>{$('nmeld').textContent=t;$('nmeld').style.color=r.ok?'var(--gr)':'var(--rot)';status()}))}
function netzPw(d){const g=d.geraete;let h;
 if(d.netz.passwort_wechsel){h='<div style="color:var(--ge)">Neues Passwort ist vorgemerkt – der Kopf stellt um, sobald alle Geräte es haben.</div>'+
  g.map(x=>zeile(e(x.id),x.netz_neu_bereit?'<span style="color:var(--gr)">bereit</span>':x.daten.netz_neu_pruef==null?'<span style="color:var(--rot)">Firmware zu alt</span>':'wartet auf Meldung')).join('')+
  '<div style="margin-top:8px"><button onclick="netzPwAktion({jetzt:true},\'Jetzt umstellen? Geräte, die noch nicht bereit sind, kommen dann nicht mehr ins Netz.\')">Jetzt umstellen</button> <button onclick="netzPwAktion({abbrechen:true})">Abbrechen</button></div>'}
 else h='<div class="d" style="font-size:13px;margin-bottom:6px">Sensor und Kamera bekommen das neue Passwort vorher und ziehen von selbst mit. Danach Handy/PC neu einwählen (QR-Code am Display unter Menü &gt; Netz).</div>'+
  '<input type="text" id="npwneu" placeholder="neues Passwort (8–63 Zeichen)" style="width:240px"> <button class="gr" onclick="netzPwAktion({passwort:$(\'npwneu\').value})">Ändern</button>';
 if($('npw').dataset.h!=h){$('npw').dataset.h=h;$('npw').innerHTML=h}}
function netzPwAktion(o,frage){if(frage&&!confirm(frage))return;fetch('/api/netz-passwort',{method:'POST',body:JSON.stringify(o)}).then(r=>r.text()).then(t=>{alert(t);status()})}
function profil(i){fetch('/api/vpd-profil?nr='+i,{method:'POST'}).then(()=>{fuehlerLaden();status()})}
function zahlE(id){const t=$(id).value.trim().replace(',','.');return t===''?null:+t}
function kalNeu(){const o={t:zahlE('kt'),r:zahlE('kr'),f:[$('kf1').checked,$('kf2').checked]};
 if((o.t!=null&&isNaN(o.t))||(o.r!=null&&isNaN(o.r))){$('kmeld').textContent='Zahl prüfen';return}
 fetch('/api/kalibrierung',{method:'POST',body:JSON.stringify(o)}).then(r=>r.text().then(t=>{$('kmeld').textContent=t;$('kmeld').style.color=r.ok?'var(--gr)':'var(--rot)';if(r.ok){$('kt').value='';$('kr').value=''}fuehlerLaden();status()}))}
function kalWeg(i){if(confirm('Diesen Kalibrierpunkt löschen?'))fetch('/api/kalibrierung/loeschen?nr='+i,{method:'POST'}).then(()=>{fuehlerLaden();status()})}
fetch('/api/zeit',{method:'POST',body:JSON.stringify({ms:Date.now()})}).finally(status);
setInterval(status,15000);
</script></body></html>)HTML";
