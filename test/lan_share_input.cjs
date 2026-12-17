// Run with: node test/lan_share_input.cjs
const fs=require('node:fs'), vm=require('node:vm'), path=require('node:path'), assert=require('node:assert/strict');
const stage=path.join(process.argv[2] || path.join(__dirname,'../gui/res/lan_share'),path.sep);
const elements=new Map(), handlers={}, storage=new Map();
function element() { return {hidden:false,checked:false,value:'',textContent:'',children:[],
  append(...v){this.children.push(...v);},replaceChildren(...v){this.children=v;},setAttribute(){}}; }
const document={getElementById(id){if(!elements.has(id)) elements.set(id,element());return elements.get(id);},
  createElement:element,addEventListener(type,fn){(handlers[type]??=[]).push(fn);}};
const pad={index:0,id:'Test Xbox',connected:true,mapping:'standard',
  axes:[0,0,0,0],buttons:Array.from({length:18},()=>({value:0,pressed:false}))};
let pads=[];
const context={window:{isSecureContext:true,addEventListener(){}},document,
  navigator:{getGamepads:()=>pads},localStorage:{getItem:k=>storage.get(k)??null,setItem:(k,v)=>storage.set(k,v)}};
vm.createContext(context);
vm.runInContext(fs.readFileSync(stage+'input.js','utf8'),context);
const input=context.window.ChiakiInput;
let active=true;
const device=input.create(()=>active);
function key(type,code){const e={code,preventDefault(){},stopPropagation(){}};for(const f of handlers[type]||[])f(e);}
key('keydown','Space');key('keydown','ArrowDown');key('keydown','KeyD');
let state=device.poll(); assert.equal(state.buttons,129);assert.equal(state.lx,32767);
key('keyup','Space');key('keyup','ArrowDown');key('keyup','KeyD');assert.equal(device.poll().buttons,0);
const cross=elements.get('keyBindings').children[0].children[1];
cross.onclick();key('keydown','KeyZ');key('keyup','KeyZ');key('keydown','KeyZ');key('keydown','Space');assert.equal(device.poll().buttons,1);
key('keyup','KeyZ');assert.equal(device.poll().buttons,0);
elements.get('resetKeys').onclick();key('keydown','Space');assert.equal(device.poll().buttons,1);key('keyup','Space');
pad.buttons[0]={value:1,pressed:true};pad.buttons[7]={value:0.5,pressed:true};pad.buttons[15]={value:1,pressed:true};
pad.axes=[0.5,-0.5,0,1];pads=[pad];state=device.poll();
assert.equal(state.buttons,33);assert.equal(state.r2,128);assert.equal(state.lx,16384);assert.equal(state.ry,32767);
active=false;assert.equal(device.poll().buttons,0);active=true;
pad.mapping='';assert.equal(device.poll().buttons,0);
pad.buttons.forEach(b=>{b.value=0;b.pressed=false;});pad.axes=[0,0,0,0];
elements.get('configurePad').onclick();device.poll();
pad.buttons[2]={value:1,pressed:true};device.poll();pad.buttons[2]={value:0,pressed:false};device.poll();
for(let i=1;i<22;i++) { if(!elements.get('skipPad').hidden) {elements.get('skipPad').onclick();device.poll();} }
assert.equal(elements.get('skipPad').hidden,true);
pad.buttons[2]={value:1,pressed:true};assert.equal(device.poll().buttons,1);
const html=fs.readFileSync(stage+'viewer.html','utf8');
for(const match of html.matchAll(/<script(?:\s[^>]*)?>([\s\S]*?)<\/script>/g)) if(match[1].trim()) new vm.Script(match[1]);
console.log('Keyboard, standard gamepad, custom mapping and viewer JavaScript passed');
