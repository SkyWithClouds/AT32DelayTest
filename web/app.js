'use strict';
const $ = id => document.getElementById(id);
const put = (id, value) => { $(id).textContent = value; };
const active = () => Boolean(session && !session.closed);
const secure = window.isSecureContext && location.protocol !== 'file:' && !!navigator.serial;
const pending = new Map();
const devices = new Map();
const history = [];
let session, state = {}, checking = false, busy = false, connecting = false, waitingBle = false;
let checkTimer, connectTimer, toastTimer, dirty = false, diagnosis, finished = false;
let samples = [], summary = null, config = null, source = null, started = null;
const advice = {
  ERR_NRF_NOT_SOLDERED:'检查 U2 焊接、RAW 供电、复位、P1.00 驱动和 MISO 短路。',
  ERR_SPI_TIMEOUT:'检查 CS、SCK、RF_IRQ、复位及模组固件。',
  ERR_SPI_BAD_CRC:'检查 SPI 引脚、串阻焊点、时钟、接地和固件版本。',
  ERR_BLE_NOT_READY:'检查蓝牙栈、固件版本和绑定存储，稍后重新自检。',
  ERR_BT_CHECK_REQUIRED:'请先执行蓝牙硬件自检。',
  ERR_NO_BASELINE:'尚未收到静态报文，请手动按下再松开目标键后重试。',
  ERR_SWD_WINDOW:'正在保留 SWD 窗口，请等到上电 2 秒后重试。',
  ERR_USB_ENUM:'USB 枚举或传输失败，请检查 J1、线缆和手柄模式。',
  ERR_BUSY:'设备正忙，请稍后重试。',
  ERR_NRF_EVENT:'无线队列或命令异常，请检查链路。',
  ERR_CDC_BACKLOG:'串口拥塞，部分数据已丢失，请重新测试。',
  ERR_USB_BACKLOG:'有线报文队列溢出，已停止测量。',
  ERR_DISCONNECTED:'目标设备未连接。',
  ERR_OVERCURRENT:'J1 异常，请检查负载和短路。'
};
function describe(code) { return [code, advice[code]].filter(Boolean).join(' · '); }
function warn(msg) {
  clearTimeout(toastTimer);
  put('toast',msg);
  $('toast').hidden = false;
  toastTimer = setTimeout(()=> $('toast').hidden = true,6500);
}
function log(dir,line) {
  history.push(dir+' '+line);
  if (history.length>300) history.shift();
  if ($('logs').parentElement.open) {
    put('logs',history.join('\n'));
    $('logs').scrollTop = $('logs').scrollHeight;
  }
}
$('logs').parentElement.ontoggle = () => put('logs',history.join('\n'));
const ms = v => Number.isFinite(v) ? (v/1000).toFixed(3) : '—';
const hz = v => Number.isFinite(v) ? v.toFixed(2) : '—';
function controls() {
  const open = active(), locked = !open || !state.bt_hw_verified || checking;
  const running = busy || state.state === 'running';
  if (locked) $('usb').checked = true;
  $('connect').disabled = !secure || connecting;
  put('connect',open?'断开串口':'连接串口');
  put('portState',open?'串口已连接':'串口未连接');
  $('portState').classList.toggle('on',open);
  put('model',state.fw_ver ? 'AT32F405 · v'+state.fw_ver+' / '+state.sysclk/1e6+' MHz' : '等待连接');
  put('wired',open ? (state.wired_connected ? '已连接' : '未连接') : '—');
  put('protocol',state.wired_connected ? state.usb_speed+' / '+state.protocol : '—');
  put('interval',state.wired_connected ? state.endpoint_binterval+' · '+state.period_us+' µs' : '—');
  $('settings').disabled = running || checking;
  $('ble').disabled = locked;
  const ble = $('ble').checked;
  const ready = ble ? state.ble_connected && !locked : state.wired_connected;
  $('start').disabled = !open || !ready || !state.armed || running || checking;
  $('stop').disabled = !open || !running || pending.has('STOP_TEST');
  $('reset').disabled = !open || running || checking || pending.has('HOST_RESET');
  $('check').disabled = !open || checking || running;
  put('check',checking?'检测中…':diagnosis || state.bt_hw_verified?'重新检测':'开启蓝牙功能');
  $('scan').disabled = locked || running || state.ble_connected || state.scanning || waitingBle;
  $('disconnect').disabled = locked || !(state.ble_connected || waitingBle);
  put('scan',state.scanning?'扫描中…':'扫描设备');
  put('bleState',locked?'':state.ble_connected?'已连接 · HOGP 通知已订阅':waitingBle?'正在连接并配对…':
      state.scanning?'正在搜索附近设备…':'未连接 · '+devices.size+' 个候选设备');
  for (const b of $('devices').querySelectorAll('button'))
    b.disabled = locked || running || waitingBle || state.ble_connected;
  $('csv').disabled = $('json').disabled = !samples.length;
  let max = config?.samples || +$('samples').value || 100;
  put('fraction',samples.length+' / '+max);
  $('progress').max = max;
  $('progress').value = samples.length;
  put('runState',running?'测量中':finished?(samples.length === max?'已完成':'已停止'):samples.length?'已中断':'待机');
  put('guide',!open?'连接 J2 至电脑，将有线 Hitbox 接入 J1。':!state.armed?'等待 PA14 的 2 秒 SWD 保护窗口结束。':
    running?(config?.trigger==='manual'?'请手动连续按键。此模式不驱动模拟开关。':'可随时按下 SW3 停止测量。'):!ready?(ble?'请先扫描并连接蓝牙 Hitbox。':'请将有线 Hitbox 接入 J1。'):
    '保持目标键松开，避免其他按键或摇杆干扰。');
  const info = source || state;
  const period = (config ? config.channel==='ble' : ble) ? 0 : info.period_us;
  put('theory',period?'端点上限 '+ +(1e6/period).toFixed(2)+' Hz':'端点理论上限 —');
}

function diagnostic(r) {
  diagnosis = r;
  const pass = !!r?.ok;
  for (const [id,ok] of [['stage1',r?.stage1_pin_ok],['stage2',r?.stage2_spi_ok]]) {
    put(id, checking?(id==='stage1'?'复位 / 检测中':'等待握手'):!r?'待检测':
      (id==='stage2' && !r.stage1_pin_ok)?'未执行':ok?'通过':'失败');
    $(id).className = r ? ok?'ok':'bad' : '';
  }
  const text = checking ? '正在检测引脚电平，随后执行 3 次 WHOAMI。' :
    !r ? '蓝牙已锁定，请先执行硬件自检。' :
    (pass ? '硬件检测通过 · 蓝牙已解锁' : '检测失败 · 禁止使用蓝牙\n'+describe(r.err))+
    (r.chip_id ? '\n芯片 '+r.chip_id+'　固件 '+r.fw_ver+'\nMAC '+r.mac+'　BLE '+(r.ble_ready?'就绪':'未就绪'):'')+
    (r.detail?'\n'+r.detail:'');
  $('identity').className = r ? pass?'ok':'bad':'';
  put('identity',text);
}

async function closePort(s,reason) {
  if (!s || s.closed) return;
  s.closed = true;
  clearTimeout(checkTimer);
  clearTimeout(connectTimer);
  for (const p of pending.values()) { clearTimeout(p.timer); p.reject(new Error(reason)); }
  pending.clear();
  busy = checking = waitingBle = false;
  state = {};
  devices.clear();
  $('devices').replaceChildren();
  diagnostic(null);
  controls();
  if (reason !== '已断开') warn(reason);
  try { await s.reader?.cancel(); } catch {}
  try { await s.loop; } catch {}
  try { await s.writer?.abort(); } catch {}
  try { s.writer?.releaseLock(); } catch {}
  try { await s.port.close(); } catch {}
}
async function readPort(s) {
  const decoder = new TextDecoder();
  let buffer = '';
  try {
    while (!s.closed) {
      const {value,done} = await s.reader.read();
      if (done) break;
      buffer += decoder.decode(value,{stream:true});
      let end;
      while ((end=buffer.indexOf('\n'))>=0) {
        const row = buffer.slice(0,end).trim();
        buffer = buffer.slice(end+1);
        if (!row) continue;
        log('←',row);
        try { receive(JSON.parse(row)); }
        catch (err) { warn('无效的设备消息 · '+err.message); }
      }
      if (buffer.length>8192) { buffer=''; warn('串口数据行过长'); }
    }
  } finally {
    s.reader.releaseLock();
  }
}
function command(cmd,params={}) {
  if (!active()) return Promise.reject(new Error('未连接串口'));
  if (pending.has(cmd)) return Promise.reject(new Error('指令仍在等待响应'));
  const s = session, raw = JSON.stringify({cmd,...params});
  return new Promise((resolve,reject)=>{
    const p = {resolve,reject,params,retries:['PING','GET_STATUS','GET_INFO'].includes(cmd)?1:0};
    pending.set(cmd,p);
    const send = () => {
      log('→',raw);
      p.timer = setTimeout(()=>{
        if (pending.get(cmd)!==p) return;
        if (p.retries-- > 0) return send();
        pending.delete(cmd);
        reject(new Error(cmd+' 应答超时'));
        controls();
      },2000);
      s.writer.write(new TextEncoder().encode(raw+'\n')).catch(()=>closePort(s,'串口写入失败'));
    };
    send();
  });
}
function act(fn) {
  return async () => {
    try { await fn(); }
    catch (e) { warn(e.message); }
    finally { controls(); }
  };
}
$('connect').onclick = act(async ()=>{
  if (active()) {
    if (busy || state.state==='running') {
      try { await command('STOP_TEST'); } catch (e) { warn(e.message); }
    }
    await closePort(session,'已断开');
    return;
  }
  connecting = true;
  controls();
  let s;
  try {
    const port = await navigator.serial.requestPort();
    await port.open({baudRate:115200,bufferSize:16384});
    s = session = {port};
    s.writer = port.writable.getWriter();
    s.reader = port.readable.getReader();
    s.loop = readPort(s);
    s.loop.then(()=>closePort(s,'串口已断开'),()=>closePort(s,'设备已拔出或读取失败'));
    await command('PING');
    await command('GET_INFO');
    if (state.hw_model!=='AT32F405-DELAY-TESTER') throw new Error('型号不匹配');
  } catch(e) {
    await closePort(s,'已断开');
    if (e.name!=='NotFoundError') throw e;
  } finally { connecting = false; }
});
if (secure) navigator.serial.addEventListener('disconnect',e=>{
  if (e.target===session?.port || e.port===session?.port) closePort(session,'设备已拔出');
});
else $('secure').classList.add('bad');
setInterval(()=>{
  if (active() && !connecting && !pending.size && !checking)
    command('GET_STATUS').catch(e=>warn(e.message));
},2000);

function receive(msg) {
  if (msg.type==='ack') {
    const p = pending.get(msg.cmd);
    if (!p) return;
    clearTimeout(p.timer);
    pending.delete(msg.cmd);
    if (!msg.ok) { p.reject(new Error(describe(msg.err))); return; }
    if (msg.cmd==='GET_INFO' || msg.cmd==='GET_STATUS') {
      Object.assign(state,msg.data);
      if (!state.bt_hw_verified && diagnosis?.ok) diagnostic({ok:false,err:state.bt_error});
      if (state.bt_hw_verified && !diagnosis) put('identity','硬件已通过自检，可重新检测查看详细信息。');
      if (state.state==='idle' && busy && !pending.has('START_TEST')) busy=false;
    } else if (msg.cmd==='START_TEST') {
      state.state='running';
      config=p.params; source={...state}; samples=[]; summary=null; finished=false;
      started=new Date().toISOString();
      redraw();
    }
    else if (msg.cmd==='STOP_TEST') { busy=false; state.state='idle'; }
    p.resolve(msg.data);
  } else if (msg.type==='bt_check') {
    clearTimeout(checkTimer);
    checking = false;
    state.bt_hw_verified = msg.ok;
    state.bt_error = msg.err;
    diagnostic(msg);
  } else if (msg.type==='event') {
    const d = msg.data;
    switch (msg.name) {
    case 'wired_connected': Object.assign(state,d,{wired_connected:true}); break;
    case 'wired_disconnected': Object.assign(state,{wired_connected:false,period_us:0}); break;
    case 'ble_scan_result': if (state.bt_hw_verified) showDevice(d); break;
    case 'ble_connected':
    case 'ble_disconnected':
      state.ble_connected = msg.name==='ble_connected';
      waitingBle=false;
      clearTimeout(connectTimer);
      if (state.ble_connected) $('ble').checked=true;
      else if (d.reason) warn('蓝牙连接结束 · 原因 '+d.reason);
      break;
    case 'error':
      if (['ERR_SPI_BAD_CRC','ERR_SPI_TIMEOUT','ERR_NRF_NOT_SOLDERED','ERR_BLE_NOT_READY'].includes(d.err)) {
        state.bt_hw_verified=false;
        diagnostic({ok:false,err:d.err});
      }
      warn(describe(d.err));
    }
  } else if (msg.type==='sample') {
    if (msg.seq!==samples.length+1) warn('样本序号不连续，请检查串口拥塞');
    samples.push(msg);
    redraw();
  } else if (msg.type==='summary') {
    summary=msg;
    busy=false; finished=true;
    state.state='idle';
    if (msg.count!==samples.length) warn('样本不完整，汇总以固件为准');
    redraw();
  }
  controls();
}

function showDevice(d) {
  devices.set(d.mac,d);
  $('devices').replaceChildren();
  for (const dev of [...devices.values()].sort((a,b)=>b.priority-a.priority || b.rssi-a.rssi)) {
    const row=document.createElement('div'), name=document.createElement('span'), btn=document.createElement('button');
    name.textContent=(dev.name || 'HID')+'  '+dev.rssi+' dBm\n'+dev.mac;
    row.className='between'; btn.className='quiet'; btn.textContent='连接';
    btn.onclick=act(async()=>{
      waitingBle=true;
      controls();
      try {
        await command('BT_CONNECT',{mac:dev.mac});
        state.scanning=false;
        connectTimer=setTimeout(()=>{
          if (waitingBle) { waitingBle=false; warn('蓝牙连接或配对超时'); controls(); }
        },18000);
      } catch(e) { waitingBle=false; throw e; }
    });
    row.append(name,btn);
    $('devices').append(row);
  }
}

$('check').onclick=act(async()=>{
  checking=true;
  state.bt_hw_verified=state.ble_connected=state.scanning=waitingBle=false;
  devices.clear();
  $('devices').replaceChildren();
  diagnostic(null); controls();
  checkTimer=setTimeout(()=>{
    checking=false;
    diagnostic({ok:false,err:'ERR_SPI_TIMEOUT'});
    controls();
  },4500);
  try { await command('BT_CHECK'); }
  catch(e) { clearTimeout(checkTimer); checking=false; diagnostic({ok:false,err:e.message}); throw e; }
});
$('scan').onclick=act(async()=>{
  devices.clear(); $('devices').replaceChildren();
  state.scanning=true; controls();
  try { await command('BT_SCAN',{duration_ms:5000}); }
  catch(e) { state.scanning=false; throw e; }
});
$('disconnect').onclick=act(()=>command('BT_DISCONNECT'));
$('reset').onclick=act(()=>command('HOST_RESET'));
$('stop').onclick=act(()=>command('STOP_TEST'));
$('settings').oninput=controls;
$('start').onclick=act(async()=>{
  for (const el of $('settings').querySelectorAll('input[type=number]')) if (!el.reportValidity()) return;
  if (+$('low').value >= +$('high').value) throw new Error('最长间隔必须大于最短间隔');
  const manual=$('mode').value==='manual';
  const opts = {channel:$('ble').checked?'ble':'wired',samples:+$('samples').value,
    pulse_ms:+$('width').value,min_gap_ms:+$('low').value,max_gap_ms:+$('high').value,
    test_mode:manual?'polling':$('mode').value,trigger:manual?'manual':'auto'};
  busy=true; controls();
  try {
    await command('START_TEST',opts);
  } catch(e) { busy=false; throw e; }
});

const keys=['min_us','avg_us','median_us','p95_us','p99_us','max_us','stddev_us'];
function stats(a) {
  if (!a.length) return {};
  a.sort((a,b)=>a-b);
  const n=a.length, avg=a.reduce((x,y)=>x+y,0)/n;
  return {min_us:a[0],avg_us:avg,median_us:(a[(n-1)>>1]+a[n>>1])/2,
    p95_us:a[Math.ceil(.95*n)-1],p99_us:a[Math.ceil(.99*n)-1],max_us:a[n-1],
    stddev_us:Math.sqrt(a.reduce((s,x)=>s+(x-avg)**2,0)/n)};
}
function redraw() {
  if (dirty) return;
  dirty=true;
  requestAnimationFrame(()=>{
    dirty=false;
    const ok=samples.filter(r=>r.valid), rows=[$('stats').insertRow(),$('stats').insertRow()];
    $('stats').replaceChildren(...rows);
    ['press','release'].forEach((name,i)=>{
      const st=summary?.[name] || stats(ok.map(r=>r[name+'_us']).filter(Number.isFinite));
      put(name+'Mean',ms(st.avg_us));
      const tag=document.createElement('i');
      tag.textContent=i?'松开':'按下';
      tag.style.color=i?'var(--orange)':'var(--teal)';
      rows[i].insertCell().append(tag);
      for (const key of keys) rows[i].insertCell().textContent=ms(st[key]);
    });
    put('rate',hz(summary?.polling.measured_hz ?? samples.at(-1)?.measured_hz));
    put('missed',summary?.timeouts ?? (samples.length?samples.filter(r=>r.timeout).length:'—'));
    put('valid','有效样本 '+(summary?.valid ?? (samples.length?ok.length:'—')));
    const p=summary?.polling;
    put('pollHint',p?.intervals?'活跃间隔 '+p.intervals+' 个　最小 / 中位 / 最大　'+
      [p.min_interval_us,p.median_interval_us,p.max_interval_us].join(' / ')+' µs':
      '仅统计 ≤ 20 ms 的活跃间隔。无连续报文时显示 —，可手动连按。');
    draw(false); draw(true);
  });
}

function draw(hist) {
  const canvas=$(hist?'dist':'trend'), ctx=canvas.getContext('2d');
  const w=canvas.clientWidth,h=canvas.clientHeight,scale=devicePixelRatio || 1;
  canvas.width=Math.round(w*scale); canvas.height=Math.round(h*scale);
  ctx.scale(scale,scale);
  const left=46,bottom=h-29,width=w-left-14,height=bottom-14;
  const colors=['#008674','#dd762e'];
  const series=['press_us','release_us'].map(k=>samples.map(r=>r.valid && Number.isFinite(r[k])?r[k]/1000:null));
  const maximum=Math.max(.1,...series.flat().filter(Number.isFinite));
  const step=10**(Math.floor(Math.log10(maximum))-1);
  const limit=Math.ceil(maximum/(4*step))*4*step;
  const bins=width>410?12:6;
  const counts=series.map(arr=>{
    const data=Array(bins).fill(0);
    for (const val of arr) if (val!==null) data[Math.min(bins-1,Math.floor(val/limit*bins))]++;
    return data;
  });
  const top=hist?Math.ceil(Math.max(1,...counts.flat())/4)*4:limit;
  const x=i=>left+width*(samples.length===1?.5:i/Math.max(1,samples.length-1));
  const y=v=>bottom-height*v/top;
  ctx.font='11px system-ui'; ctx.textBaseline='middle'; ctx.fillStyle='#617881';
  ctx.textAlign='right'; ctx.strokeStyle='#e0e9ea';
  for (let i=0;i<=4;i++) {
    const val=top*i/4;
    ctx.fillText(+val.toFixed(3),left-9,y(val));
    ctx.beginPath(); ctx.moveTo(left,y(val)); ctx.lineTo(w-14,y(val)); ctx.stroke();
  }
  ctx.textAlign='center';
  if (!series.flat().some(Number.isFinite)) {
    ctx.fillText('等待有效延迟样本',left+width/2,h/2);
    return;
  }
  if (hist) {
    const bw=width/bins;
    for(let i=0;i<=bins;i+=2) {
      ctx.fillStyle='#617881';
      ctx.fillText(+((limit*i)/bins).toFixed(2)+(i===bins?' ms':''),left+i*bw-(i===bins?10:0),h-11);
    }
    counts.forEach((arr,j)=>{
      ctx.fillStyle=colors[j];
      arr.forEach((v,i)=>ctx.fillRect(left+i*bw+(j?.51:.09)*bw,y(v),bw*.4,bottom-y(v)));
    });
  } else {
    const ticks=Math.min(Math.max(2,Math.floor(width/70)),samples.length);
    for(let i=0;i<ticks;i++) {
      const index=Math.round(i*(samples.length-1)/Math.max(1,ticks-1));
      ctx.fillText('#'+samples[index].seq,x(index),h-11);
    }
    series.forEach((arr,j)=>{
      ctx.strokeStyle=ctx.fillStyle=colors[j]; ctx.lineWidth=1.8;
      ctx.beginPath(); let gap=true;
      arr.forEach((v,i)=>{
        if (v===null) { gap=true; return; }
        if (gap) ctx.moveTo(x(i),y(v)); else ctx.lineTo(x(i),y(v));
        gap=false;
      });
      ctx.stroke();
      if (samples.length<=160) arr.forEach((v,i)=>{
        if (v===null) return;
        ctx.beginPath(); ctx.arc(x(i),y(v),2.6,0,2*Math.PI); ctx.fill();
      });
    });
  }
}
$('trend').onpointermove=e=>{
  if (!samples.length) return;
  const i=Math.round(Math.max(0,Math.min(1,(e.offsetX-46)/($('trend').clientWidth-60)))*(samples.length-1));
  const s=samples[i];
  put('tip','#'+s.seq+'　'+(s.timeout?'超时':ms(s.press_us)+' / '+ms(s.release_us)+' ms'));
  $('tip').style.left=Math.max(12,Math.min(e.offsetX+20,$('trend').clientWidth-$('tip').offsetWidth))+'px';
};
$('trend').onpointerleave=()=>put('tip','');
function save(json) {
  const fields=['seq','channel','press_us','release_us','valid','timeout','report_hex','measured_hz'];
  const data=json?JSON.stringify({started,config,source,samples,summary},null,2):
    '\uFEFF'+[fields,...samples.map(s=>fields.map(k=>s[k]??''))].map(r=>r.join(',')).join('\r\n');
  const link=document.createElement('a');
  link.href=URL.createObjectURL(new Blob([data],{type:json?'application/json':'text/csv;charset=utf-8'}));
  link.download='hitbox-'+Date.now()+(json?'.json':'.csv');
  link.click();
  setTimeout(()=>URL.revokeObjectURL(link.href),2000);
}
$('csv').onclick=()=>save(false);
$('json').onclick=()=>save(true);
window.addEventListener('resize',redraw);
controls(); redraw();
