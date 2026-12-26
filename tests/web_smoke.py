"""Browser smoke test with a simulated Web Serial port. No physical measurements."""
import json
import os
import threading
from functools import partial
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from playwright.sync_api import sync_playwright

web = Path(__file__).resolve().parents[1] / "web"
server = ThreadingHTTPServer(("127.0.0.1", 0), partial(SimpleHTTPRequestHandler, directory=str(web)))
threading.Thread(target=server.serve_forever, daemon=True).start()

mock = r"""
let controller;
window.calls=[];
const info={hw_model:'AT32F405-DELAY-TESTER',fw_ver:'1.0.0',sysclk:216000000,
  wired_connected:true,usb_speed:'HS',protocol:'HID',endpoint_binterval:1,period_us:125,
  armed:true,bt_hw_verified:false,ble_connected:false,state:'idle'};
window.fail=true;
window.send = data=>{
  const a=new TextEncoder().encode(JSON.stringify(data)+'\n');
  controller.enqueue(a.slice(0,13)); controller.enqueue(a.slice(13));
};
const port={
  open:async()=>{}, close:async()=>{},
  readable:new ReadableStream({start(c){controller=c}}),
  writable:new WritableStream({write(bytes){
    const {cmd,...p}=JSON.parse(new TextDecoder().decode(bytes));
    calls.push(cmd);
    if(cmd==='PING' && calls.length===1) return;
    send({type:'ack',ok:true,cmd,data:{...info}});
    if(cmd==='BT_CHECK'){
      info.bt_hw_verified=!fail;
      send({type:'bt_check',ok:!fail,stage1_pin_ok:!fail,stage2_spi_ok:!fail,
        chip_id:'0x00052840',mac:'11:22:33:44:55:66',fw_ver:'1.0.0',ble_ready:!fail,
        err:fail?'ERR_NRF_NOT_SOLDERED':'NONE'});
    }
    if(cmd==='BT_SCAN')send({type:'event',name:'ble_scan_result',data:{name:'测试手柄',rssi:-40,mac:'11:22:33:44:55:66'}});
    if(cmd==='BT_CONNECT'){ info.ble_connected=true;send({type:'event',name:'ble_connected',data:{}}); }
    if(cmd==='BT_DISCONNECT'){info.ble_connected=false;send({type:'event',name:'ble_disconnected',data:{}});}
    if(cmd==='START_TEST'){
      info.state='running';
      setTimeout(()=>{
        for(let i=1;i<=p.samples;i++)send({type:'sample',seq:i,valid:i!==3,timeout:i===3,
          channel:p.channel,press_us:1200+(i%4)*250,release_us:700+(i%3)*340,measured_hz:8000,report_hex:'A0'});
        info.state='idle';
        const press={min_us:1200,avg_us:1500,median_us:1450,p95_us:1950,p99_us:1950,max_us:1950,stddev_us:260};
        send({type:'summary',channel:p.channel,count:p.samples,valid:p.samples-1,timeouts:1,press,release:press,
          polling:{measured_hz:8000,intervals:8200,min_interval_us:122,median_interval_us:125,max_interval_us:129}});
      },80);
    }
  }})
};
const serial=new EventTarget();
serial.requestPort=async()=>port;
window.unplug=()=>serial.dispatchEvent(Object.assign(new Event('disconnect'),{port}));
Object.defineProperty(navigator,'serial',{value:serial});
"""
with sync_playwright() as playwright:
    browser = playwright.chromium.launch(channel=os.getenv("BROWSER_CHANNEL","chrome"),headless=True)
    page = browser.new_page(viewport={"width":1320,"height":1110})
    errors=[]
    page.on("pageerror",lambda e: errors.append(str(e)))
    page.add_init_script(mock)
    page.goto(f"http://127.0.0.1:{server.server_port}")
    page.set_default_timeout(5200)
    assert page.is_disabled("#ble") and page.is_disabled("#start")
    page.click("#connect")
    page.wait_for_selector("#start:enabled")
    assert page.evaluate("calls.filter(c=>c==='PING').length") == 2
    page.fill("#samples","12")
    page.click("#start")
    page.wait_for_function("document.querySelector('#runState').textContent==='已完成'")
    assert page.inner_text("#rate")=="8000.00" and page.inner_text("#missed")=="1"
    for fmt in ["csv","json"]:
        with page.expect_download() as download:
            page.click("#"+fmt)
        raw=download.value.path().read_text(encoding='utf-8-sig')
        if fmt=="json":
            data=json.loads(raw)
            assert len(data['samples'])==12 and data['summary']['timeouts']==1
        else:
            assert len(raw.splitlines())==13
    if os.getenv('SMOKE_SCREEN'):
        page.screenshot(path=os.environ['SMOKE_SCREEN'],full_page=True)
    page.click("#check")
    page.wait_for_function("document.querySelector('#identity').textContent.includes('ERR_NRF_NOT_SOLDERED')")
    assert page.is_disabled("#ble") and page.is_disabled("#scan")
    page.evaluate("window.fail=false")
    page.click("#check")
    page.wait_for_selector("#scan:enabled")
    page.click("#scan")
    page.click("#devices button")
    page.wait_for_selector("#disconnect:enabled")
    page.wait_for_function("document.querySelector('#ble').checked")
    page.click("#disconnect")
    page.set_viewport_size({"width":375,"height":800})
    assert page.evaluate('document.documentElement.scrollWidth') <= 375
    page.evaluate("unplug()")
    page.wait_for_selector("#start:disabled")
    assert page.is_disabled("#ble") and not errors, errors
    browser.close()
    print("Web Serial, retry, charts, export, BT gate, narrow screen, unplug: PASS")
server.shutdown()
