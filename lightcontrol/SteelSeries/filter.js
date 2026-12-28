'use strict';
const hid = Process.getModuleByName('hid.dll');
const attrs = new NativeFunction(hid.getExportByName('HidD_GetAttributes'), 'uint8', ['pointer','pointer']);
let blocked = 0, asyncSkipped = 0;
const ptrSize = Process.pointerSize;
function match(h, p, n) {
  try {
    if (n !== 64 && n !== 65 || p.isNull()) return false;
    const o = p.readU8() === 0 ? 1 : 0;
    if (p.add(o).readU8() !== 0x21 || p.add(o+1).readU8() !== 0xff || p.add(o+2).readU8() !== 3) return false;
    const a = Memory.alloc(12); a.writeU32(12);
    if (!attrs(h,a)) return false;
    return a.add(4).readU16() === 0x1038 && a.add(6).readU16() === 0x183c;
  } catch (_) { return false; }
}
function report(name) {
  blocked++; if (blocked === 1 || blocked % 100 === 0) send({blocked, api:name});
}
for (const name of ['HidD_SetOutputReport','HidD_SetFeature']) {
  const addr = hid.getExportByName(name);
  const orig = new NativeFunction(addr,'uint8',['pointer','pointer','uint32']);
  Interceptor.replace(addr,new NativeCallback(function(h,p,n){
    if (match(h,p,n)) { report(name); return 1; }
    return orig(h,p,n);
  },'uint8',['pointer','pointer','uint32']));
}
function resolve(name, optional = false) {
  for (const moduleName of ['KernelBase.dll', 'kernel32.dll']) {
    const mod = Process.findModuleByName(moduleName);
    const addr = mod && mod.findExportByName(name);
    if (addr) return addr;
  }
  if (optional) return null;
  throw new Error('Required Windows export missing: ' + name);
}
const w = resolve('WriteFile');
const setEvent = new NativeFunction(resolve('SetEvent'), 'int', ['pointer']);
const post = new NativeFunction(resolve('PostQueuedCompletionStatus'), 'int', ['pointer','uint32','pointer','pointer']);
const ports = new Map(), modes = new Map();
Interceptor.attach(resolve('CreateIoCompletionPort'), {
  onEnter(args) { this.h = args[0]; this.key = args[2]; },
  onLeave(ret) { if (!ret.isNull() && !this.h.equals(ptr(-1))) ports.set(this.h.toString(), {port:ptr(ret.toString()), key:this.key}); }
});
const modesAddress = resolve('SetFileCompletionNotificationModes', true);
if (modesAddress) Interceptor.attach(modesAddress, {
  onEnter(args) { this.h = args[0].toString(); this.mode = args[1].toInt32(); },
  onLeave(ret) { if (ret.toInt32()) modes.set(this.h,this.mode); }
});
else send({warning:'Optional completion-mode API unavailable; unknown completion modes remain a limitation'});
Interceptor.attach(resolve('CloseHandle'), {
  onEnter(args) { this.h = args[0].toString(); },
  onLeave(ret) { if (ret.toInt32()) { ports.delete(this.h); modes.delete(this.h); } }
});
function complete(h,n,written,ov) {
  const rawEvent = ov.add(2*ptrSize+8).readPointer();
  const lowBit = rawEvent.and(ptr(1)).toInt32() !== 0;
  const event = rawEvent.and(ptr(-2));
  const port = ports.get(h.toString());
  const mode = modes.get(h.toString()) || 0;
  // Existing IOCP associations cannot be discovered reliably here. Event-based
  // HID writes are the experimental target; unknown eventless writes pass through.
  if (event.isNull() && !port) return false;
  ov.writePointer(ptr(0)); // STATUS_SUCCESS
  ov.add(ptrSize).writePointer(ptr(n)); // InternalHigh: bytes transferred
  if (!written.isNull()) written.writeU32(n);
  if (!event.isNull() && !setEvent(event)) send({warning:'SetEvent failed after synthetic completion'});
  if (port && !lowBit && !(mode & 1)) {
    if (!post(port.port,n,port.key,ov)) send({warning:'IOCP post failed after synthetic completion'});
  }
  return true;
}
const original = new NativeFunction(w,'int',['pointer','pointer','uint32','pointer','pointer']);
Interceptor.replace(w,new NativeCallback(function(h,p,n,written,ov){
  if (match(h,p,n)) {
    if (ov.isNull()) {
      if (!written.isNull()) written.writeU32(n);
      report('WriteFile'); return 1;
    }
    if (complete(h,n,written,ov)) { report('WriteFile overlapped'); return 1; }
    asyncSkipped++; if (asyncSkipped === 1 || asyncSkipped % 100 === 0) send({warning:'Eventless overlapped write with unknown completion port passed through', skipped:asyncSkipped});
  }
  return original(h,p,n,written,ov);
},'int',['pointer','pointer','uint32','pointer','pointer']));
send({status:'v0.2.1 experimental filter attached; waiting for matching reports'});
