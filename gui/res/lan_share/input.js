// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL
(() => {
  'use strict';
  const buttons = [
    ['cross',1,'Cross / A','Space'], ['circle',2,'Circle / B','KeyE'],
    ['square',4,'Square / X','KeyQ'], ['triangle',8,'Triangle / Y','KeyR'],
    ['left',16,'D-pad left','ArrowLeft'], ['right',32,'D-pad right','ArrowRight'],
    ['up',64,'D-pad up','ArrowUp'], ['down',128,'D-pad down','ArrowDown'],
    ['l1',256,'L1 / LB','Digit1'], ['r1',512,'R1 / RB','Digit2'],
    ['l3',1024,'L3 / left stick click','ShiftLeft'], ['r3',2048,'R3 / right stick click','ShiftRight'],
    ['options',4096,'Options / Menu','Enter'], ['share',8192,'Create / Share / View','Backspace'],
    ['touch',16384,'Touchpad click','Tab'], ['ps',32768,'PS / Guide','KeyP']
  ];
  const axes = [
    ['lx','Left stick right','KeyD','KeyA'], ['ly','Left stick down','KeyS','KeyW'],
    ['rx','Right stick right','KeyL','KeyJ'], ['ry','Right stick down','KeyK','KeyI']
  ];
  const triggers = [['l2','L2 / LT','Digit3'], ['r2','R2 / RT','Digit4']];
  const standard = {
    buttons: {cross:0,circle:1,square:2,triangle:3,l1:4,r1:5,share:8,options:9,l3:10,r3:11,
      up:12,down:13,left:14,right:15,ps:16,touch:17,l2:6,r2:7},
    axes: {lx:{index:0,sign:1},ly:{index:1,sign:1},rx:{index:2,sign:1},ry:{index:3,sign:1}}
  };
  const defaults = () => {
    const keys = {};
    buttons.forEach(([id,, ,key]) => keys[id]=key);
    triggers.forEach(([id,,key]) => keys[id]=key);
    axes.forEach(([id,,pos,neg]) => { keys[id+'+']=pos; keys[id+'-']=neg; });
    return keys;
  };
  const read = (key, fallback) => {
    try { const value=JSON.parse(localStorage.getItem(key)); return value===null ? fallback : value; } catch { return fallback; }
  };
  const save = (key, value) => { try { localStorage.setItem(key,JSON.stringify(value)); } catch {} };
  const clamp = v => Math.max(-1,Math.min(1,Number(v)||0));
  const keyName = code => (code||'').replace(/^Key/,'').replace(/^Digit/,'').replace(/^Arrow/,'Arrow ').replace(/^Shift/,'Shift ');
  const buttonValue = (pad, ref) => {
    if(typeof ref==='number') return Math.max(0,Math.min(1,pad.buttons[ref]?.value || (pad.buttons[ref]?.pressed ? 1 : 0)));
    if(!ref || ref.kind!=='axis') return 0;
    return Math.max(0,Math.min(1,((pad.axes[ref.index]||0)-ref.rest)*ref.sign/ref.span));
  };
  const axisValue = (pad, ref) => {
    if(!ref) return 0;
    const v=clamp(pad.axes[ref.index])*ref.sign;
    return Math.abs(v)<0.12 ? 0 : Math.round(v*32767);
  };
  const empty = () => ({buttons:0,lx:0,ly:0,rx:0,ry:0,l2:0,r2:0});
  function mapPad(pad, mapping) {
    const result=empty();
    buttons.forEach(([id,bit])=>{if(buttonValue(pad,mapping.buttons[id])>0.5) result.buttons|=bit;});
    triggers.forEach(([id])=>{result[id]=Math.round(buttonValue(pad,mapping.buttons[id])*255);});
    axes.forEach(([id])=>{result[id]=axisValue(pad,mapping.axes[id]);});
    return result;
  }
  function create(isActive) {
    const keys=Object.assign(defaults(),read('chiaki.keys.v1',{}));
    const held=new Set();
    let cachedId='', cachedMapping=null;
    const panel=document.getElementById('inputPanel'), enabled=document.getElementById('keyboardEnabled');
    const keyList=document.getElementById('keyBindings'), padSelect=document.getElementById('padSelect');
    const padStatus=document.getElementById('padStatus'), configure=document.getElementById('configurePad');
    const resetPad=document.getElementById('resetPad'), wizardText=document.getElementById('padWizard');
    const skipPad=document.getElementById('skipPad');
    let keyEnabled=read('chiaki.keyboard.enabled',true)!==false, selected='', binding=null, wizard=null, lastList='';
    enabled.checked=keyEnabled;
    enabled.onchange=()=>{keyEnabled=enabled.checked; held.clear(); save('chiaki.keyboard.enabled',keyEnabled);};
    const actions=buttons.map(([id,,label])=>[id,label])
      .concat(triggers.map(([id,label])=>[id,label]))
      .concat(axes.flatMap(([id,label])=>[[id+'+',label],[id+'-',label.replace(/right$/,'left').replace(/down$/,'up')]]));
    function renderKeys() {
      keyList.replaceChildren();
      actions.forEach(([id,label])=>{
        const row=document.createElement('div'), title=document.createElement('span'), button=document.createElement('button');
        title.textContent=label; button.textContent=binding===id ? 'Press a key…' : keyName(keys[id]) || 'Unbound';
        button.onclick=()=>{binding=id; held.clear(); renderKeys();};
        row.append(title,button); keyList.append(row);
      });
    }
    document.getElementById('resetKeys').onclick=()=>{
      Object.assign(keys,defaults()); binding=null; held.clear(); save('chiaki.keys.v1',keys); renderKeys();
    };
    document.addEventListener('keydown',e=>{
      if(binding) {
        e.preventDefault(); e.stopPropagation();
        if(e.repeat) return;
        if(e.code!=='Escape') {
          Object.keys(keys).forEach(id=>{if(keys[id]===e.code) keys[id]='';});
          keys[binding]=e.code; save('chiaki.keys.v1',keys);
        }
        binding=null; renderKeys(); return;
      }
      if(!keyEnabled || !isActive() || e.ctrlKey || e.altKey || e.metaKey) return;
      if(Object.values(keys).includes(e.code)) { e.preventDefault(); held.add(e.code); }
    },true);
    document.addEventListener('keyup',e=>{held.delete(e.code);},true);
    const reset=()=>held.clear();
    window.addEventListener('blur',reset);
    document.addEventListener('visibilitychange',()=>{if(document.hidden) reset();});
    padSelect.onchange=()=>{selected=padSelect.value; wizard=null; wizardText.textContent='';};
    configure.onclick=()=>{
      const pad=getPads().find(p=>String(p.index)===selected);
      if(!pad) return;
      const steps=buttons.map(([id,,label])=>['button',id,label])
        .concat(triggers.map(([id,label])=>['button',id,label]))
        .concat(axes.map(([id,label])=>['axis',id,label]));
      wizard={padIndex:pad.index,id:pad.id,steps,index:0,mapping:{buttons:{},axes:{}},baseline:null,waiting:true};
      wizardText.textContent='Release all buttons and center both sticks.';
      skipPad.hidden=false;
    };
    function advanceWizard(pad,label) {
      const w=wizard;
      w.index++;
      if(w.index===w.steps.length) {
        save('chiaki.pad.v1.'+pad.id,w.mapping); wizard=null; skipPad.hidden=true;
        wizardText.textContent='Controller mapping saved.';
      } else {
        w.waiting=true; wizardText.textContent='Release '+label+' and center the sticks.';
      }
    }
    skipPad.onclick=()=>{
      const pad=getPads().find(p=>wizard && p.index===wizard.padIndex && p.id===wizard.id);
      if(pad) advanceWizard(pad,wizard.steps[wizard.index][2]);
    };
    resetPad.onclick=()=>{
      const pad=getPads().find(p=>String(p.index)===selected);
      if(pad) save('chiaki.pad.v1.'+pad.id,null);
      wizard=null; skipPad.hidden=true; wizardText.textContent='Default mapping restored.';
    };
    function getPads() {
      try { return Array.from(navigator.getGamepads ? navigator.getGamepads() : []).filter(p=>p && p.connected); }
      catch { return []; }
    }
    function configureStep(pad) {
      if(!wizard || wizard.padIndex!==pad.index || wizard.id!==pad.id) return;
      const w=wizard, vals=Array.from(pad.axes,clamp);
      const pressed=Array.from(pad.buttons,b=>b.value || (b.pressed?1:0));
      if(!w.baseline) {
        if(pressed.some(v=>v>0.3)) return;
        w.baseline=vals; w.waiting=false;
        wizardText.textContent='Press or move '+w.steps[w.index][2]+'.'; return;
      }
      const diffs=vals.map((v,i)=>v-(w.baseline[i]||0));
      if(w.waiting) {
        if(pressed.some(v=>v>0.3) || diffs.some(v=>Math.abs(v)>0.25)) return;
        w.waiting=false; wizardText.textContent='Press or move '+w.steps[w.index][2]+'.'; return;
      }
      const [kind,id,label]=w.steps[w.index];
      const bi=pressed.findIndex(v=>v>0.65);
      let ai=-1;
      diffs.forEach((v,i)=>{if(Math.abs(v)>0.65 && (ai<0 || Math.abs(v)>Math.abs(diffs[ai]))) ai=i;});
      if(kind==='axis') {
        if(ai<0) return;
        w.mapping.axes[id]={index:ai,sign:Math.sign(diffs[ai])};
      } else {
        if(bi>=0) w.mapping.buttons[id]=bi;
        else if(ai>=0) w.mapping.buttons[id]={kind:'axis',index:ai,sign:Math.sign(diffs[ai]),
          rest:w.baseline[ai],span:Math.max(0.5,Math.sign(diffs[ai])*(Math.sign(diffs[ai])-w.baseline[ai]))};
        else return;
      }
      advanceWizard(pad,label);
    }
    function poll() {
      if(!panel.hidden || wizard) cachedId=null;
      const pads=getPads();
      const list=JSON.stringify(pads.map(p=>[p.index,p.id]));
      if(list!==lastList) {
        lastList=list; padSelect.replaceChildren();
        if(!pads.some(p=>String(p.index)===selected)) selected=pads.length ? String(pads[0].index) : '';
        pads.forEach(p=>{
          const option=document.createElement('option'); option.value=String(p.index);
          option.textContent=p.id || ('Controller '+p.index); padSelect.append(option);
        });
        padSelect.value=selected;
        if(wizard && !pads.some(p=>p.index===wizard.padIndex && p.id===wizard.id)) { wizard=null; skipPad.hidden=true; wizardText.textContent='Controller disconnected.'; }
      }
      const pad=pads.find(p=>String(p.index)===selected);
      if(configure.disabled!==!pad) configure.disabled=resetPad.disabled=!pad;
      let status;
      if(!window.isSecureContext) status='Gamepads require HTTPS or localhost. See LAN HTTPS setup.';
      else if(!navigator.getGamepads) status='This browser does not expose the Gamepad API.';
      else if(!pad) status='Connect a controller and press a button to detect it.';
      else status=pad.mapping==='standard' ? 'Standard controller detected.' : 'Custom mapping required unless configured.';
      if(padStatus.textContent!==status) padStatus.textContent=status;
      if(pad && wizard) configureStep(pad);
      const result=empty();
      if(!isActive()) { held.clear(); return result; }
      if(keyEnabled) {
        const down=id=>keys[id] && held.has(keys[id]);
        buttons.forEach(([id,bit])=>{if(down(id)) result.buttons|=bit;});
        triggers.forEach(([id])=>{if(down(id)) result[id]=255;});
        axes.forEach(([id])=>{result[id]=((down(id+'+')?1:0)-(down(id+'-')?1:0))*32767;});
      }
      if(pad && !wizard) {
        if(cachedId!==pad.id) { cachedMapping=read('chiaki.pad.v1.'+pad.id,null); cachedId=pad.id; }
        const custom=cachedMapping;
        const mapping=custom || (pad.mapping==='standard' ? standard : null);
        if(mapping) {
          const p=mapPad(pad,mapping); result.buttons|=p.buttons;
          ['lx','ly','rx','ry'].forEach(id=>{if(!result[id]) result[id]=p[id];});
          result.l2=Math.max(result.l2,p.l2); result.r2=Math.max(result.r2,p.r2);
        }
      }
      return result;
    }
    renderKeys();
    return {poll,reset};
  }
  window.ChiakiInput={create,mapPad,standard,empty};
})();
