#!/usr/bin/env python3
"""Owned-child X11 acceptance driver; not an Editor or Control Host tool.

Run the acceptance suite on its own Xvfb display. This process launches exactly
one Editor, routes input/capture only to that child's windows and uses parent
ptrace to suspend only its main thread. It never changes ptrace policy.
"""
import argparse,ctypes as C,ctypes.util,hashlib,json,os,pathlib,select,signal,struct,subprocess,sys,time,zlib

L=C.c_ulong;P=C.c_void_p
class Attributes(C.Structure):
    _fields_=[('x',C.c_int),('y',C.c_int),('width',C.c_int),('height',C.c_int),('border_width',C.c_int),('depth',C.c_int),('visual',P),('root',L),('window_class',C.c_int),('bit_gravity',C.c_int),('win_gravity',C.c_int),('backing_store',C.c_int),('backing_planes',L),('backing_pixel',L),('save_under',C.c_int),('colormap',L),('map_installed',C.c_int),('map_state',C.c_int),('all_event_masks',C.c_long),('your_event_mask',C.c_long),('do_not_propagate_mask',C.c_long),('override_redirect',C.c_int),('screen',P)]
class ClientData(C.Union):_fields_=[('b',C.c_char*20),('s',C.c_short*10),('l',C.c_long*5)]
class ClientMessage(C.Structure):
    _fields_=[('type',C.c_int),('serial',L),('send_event',C.c_int),('display',P),('window',L),('message_type',L),('format',C.c_int),('data',ClientData)]
class Button(C.Structure):
    _fields_=[('type',C.c_int),('serial',L),('send_event',C.c_int),('display',P),('window',L),('root',L),('subwindow',L),('time',L),('x',C.c_int),('y',C.c_int),('x_root',C.c_int),('y_root',C.c_int),('state',C.c_uint),('button',C.c_uint),('same_screen',C.c_int)]
class Event(C.Union):_fields_=[('type',C.c_int),('client',ClientMessage),('button',Button),('pad',C.c_long*24)]
class Image(C.Structure):
    _fields_=[('width',C.c_int),('height',C.c_int),('xoffset',C.c_int),('format',C.c_int),('data',P),('byte_order',C.c_int),('bitmap_unit',C.c_int),('bitmap_bit_order',C.c_int),('bitmap_pad',C.c_int),('depth',C.c_int),('bytes_per_line',C.c_int),('bits_per_pixel',C.c_int),('red_mask',L),('green_mask',L),('blue_mask',L)]

def require(value,message='Owned Editor UI evidence unavailable'):
    if not value:raise RuntimeError(message)

def require_private_display():
    display=os.environ.get('DISPLAY','').split('.')[0]
    require(display.startswith(':') and display[1:].isdigit(),'An xvfb-run display is required')
    server=int(pathlib.Path('/tmp',f'.X{display[1:]}-lock').read_text().strip())
    require(pathlib.Path('/proc',str(server),'exe').resolve().name=='Xvfb','Refusing a shared desktop display')
    status=pathlib.Path('/proc',str(server),'status').read_text()
    parent=int(next(line.split()[1] for line in status.splitlines() if line.startswith('PPid:')))
    require(b'xvfb-run' in pathlib.Path('/proc',str(parent),'cmdline').read_bytes(),'Xvfb must belong to this acceptance session')
    ancestor=os.getppid()
    while ancestor>1 and ancestor!=parent:
        stat=pathlib.Path('/proc',str(ancestor),'status').read_text()
        ancestor=int(next(line.split()[1] for line in stat.splitlines() if line.startswith('PPid:')))
    require(ancestor==parent,'Refusing another acceptance session display')

class X11:
    def __init__(self):
        self.x=C.CDLL(ctypes.util.find_library('X11'))
        def declare(name,result,args):
            fn=getattr(self.x,name);fn.restype=result;fn.argtypes=args;return fn
        self.open=declare('XOpenDisplay',P,[C.c_char_p]);self.close=declare('XCloseDisplay',C.c_int,[P])
        self.root_fn=declare('XDefaultRootWindow',L,[P]);self.atom_fn=declare('XInternAtom',L,[P,C.c_char_p,C.c_int])
        self.query=declare('XQueryTree',C.c_int,[P,L,C.POINTER(L),C.POINTER(L),C.POINTER(C.POINTER(L)),C.POINTER(C.c_uint)])
        self.property=declare('XGetWindowProperty',C.c_int,[P,L,L,C.c_long,C.c_long,C.c_int,L,C.POINTER(L),C.POINTER(C.c_int),C.POINTER(L),C.POINTER(L),C.POINTER(P)])
        self.attributes=declare('XGetWindowAttributes',C.c_int,[P,L,C.POINTER(Attributes)])
        self.free=declare('XFree',C.c_int,[P]);self.flush=declare('XFlush',C.c_int,[P]);self.sync=declare('XSync',C.c_int,[P,C.c_int])
        self.send=declare('XSendEvent',C.c_int,[P,L,C.c_int,C.c_long,C.POINTER(Event)])
        self.pending=declare('XPending',C.c_int,[P]);self.next=declare('XNextEvent',C.c_int,[P,C.POINTER(Event)])
        self.choose=declare('XSelectInput',C.c_int,[P,L,C.c_long]);self.focus=declare('XSetInputFocus',C.c_int,[P,L,C.c_int,L])
        self.raise_window=declare('XRaiseWindow',C.c_int,[P,L])
        self.warp=declare('XWarpPointer',C.c_int,[P,L,L,C.c_int,C.c_int,C.c_uint,C.c_uint,C.c_int,C.c_int])
        self.get_image=declare('XGetImage',C.POINTER(Image),[P,L,C.c_int,C.c_int,C.c_uint,C.c_uint,L,C.c_int])
        self.destroy_image=declare('XDestroyImage',C.c_int,[C.POINTER(Image)])
        self.keycode=declare('XKeysymToKeycode',C.c_uint,[P,L])
        callback=C.CFUNCTYPE(C.c_int,P,P)
        self.error_callback=callback(lambda _display,_error:0)
        self.x.XSetErrorHandler.argtypes=[callback];self.x.XSetErrorHandler(self.error_callback)
        self.display=self.open(None);require(self.display,'A dedicated X11/Xvfb display is required')
        self.root=self.root_fn(self.display);self.choose(self.display,self.root,1<<19)
    def atom(self,name):return self.atom_fn(self.display,name.encode(),False)
    def value(self,window,name):
        kind=L();format=C.c_int();count=L();remaining=L();data=P()
        if self.property(self.display,window,self.atom(name),0,1024,False,0,C.byref(kind),C.byref(format),C.byref(count),C.byref(remaining),C.byref(data)) or not data.value:return None
        try:
            if format.value==32:return int(C.cast(data,C.POINTER(L))[0]) if count.value else None
            if format.value==8:return C.string_at(data,count.value).decode('utf8','replace')
            return None
        finally:self.free(data)
    def windows(self,pid,minimum=(320,170)):
        queue=[self.root];found=[];seen=set();mapped=[]
        while queue and len(seen)<10000:
            window=queue.pop()
            if window in seen:continue
            seen.add(window);root=L();parent=L();children=C.POINTER(L)();count=C.c_uint()
            if self.query(self.display,window,C.byref(root),C.byref(parent),C.byref(children),C.byref(count)):
                try:queue.extend(children[i] for i in range(min(count.value,10000)))
                finally:
                    if children:self.free(children)
            info=Attributes()
            if not self.attributes(self.display,window,C.byref(info)):continue
            owner=self.value(window,'_NET_WM_PID')
            if info.map_state==2 and window!=self.root and len(mapped)<12:mapped.append({'pid':owner,'width':info.width,'height':info.height,'title':self.value(window,'_NET_WM_NAME') or self.value(window,'WM_NAME')})
            if owner!=pid:continue
            if info.map_state==2 and info.width>=minimum[0] and info.height>=minimum[1]:
                found.append((window,info,self.value(window,'_NET_WM_NAME') or self.value(window,'WM_NAME') or ''))
        require(found,'No mapped window owned by the test Editor; requested='+str(pid)+' mapped='+json.dumps(mapped))
        return sorted(found,key=lambda item:item[1].width*item[1].height,reverse=True)
    def discard_scene_dialog(self,editor_pid,evidence_root):
        # portable-file-dialogs forks this exact zenity command. Limit input to
        # that owned child and the three-button disposable-scene confirmation.
        expected=['--question','--switch','--extra-button=Cancel','--extra-button=No','--extra-button=Yes',
                  '--title','Unsaved Scene Changes','--width=300','--height=0','--no-markup','--text',
                  'The current scene has unsaved changes.\n\nDo you want to save them before continuing?',
                  '--icon-name=dialog-question']
        candidates=[]
        for process in pathlib.Path('/proc').iterdir():
            if not process.name.isdigit():continue
            try:
                fields=(process/'stat').read_text().rsplit(')',1)[1].split()
                if int(fields[1])!=editor_pid or process.stat().st_uid!=os.getuid():continue
                if (process/'exe').resolve()!=pathlib.Path('/usr/bin/zenity').resolve():continue
                arguments=(process/'cmdline').read_bytes().rstrip(b'\0').split(b'\0')
                if [arg.decode('utf8') for arg in arguments[1:]]!=expected:continue
                candidates.append((int(process.name),fields[19]))
            except (OSError,ValueError,IndexError):continue
        require(len(candidates)==1,'No supported owned save dialog; refusing generic input')
        pid,start=candidates[0];window,info,title=self.windows(pid,(200,80))[0]
        require(title=='Unsaved Scene Changes','Unexpected owned dialog title')
        output=evidence_root/f'linux-save-dialog-{pid}-{start}.png'
        self.capture(window,info,output)
        fields=pathlib.Path('/proc',str(pid),'stat').read_text().rsplit(')',1)[1].split()
        require(int(fields[1])==editor_pid and fields[19]==start,'Owned dialog identity changed')
        # GTK's verified Cancel/No/Yes action row is aligned to the right edge.
        require(info.width>=300 and info.height>=100,'Unsupported owned dialog geometry')
        self.click(window,info,info.width-140,info.height-25,server_input=True)
        return {'processId':editor_pid,'action':'Discard','responsive':False,'processStartedAt':None,
                'observedAt':time.strftime('%Y-%m-%dT%H:%M:%SZ',time.gmtime()),
                'window':{'Handle':window,'Title':title,'Class':'OwnedSaveDialog','Thread':pid,
                          'Bounds':{'Left':info.x,'Top':info.y,'Right':info.x+info.width,'Bottom':info.y+info.height}},
                'discard':{'processId':pid,'title':title,'choice':'No','capture':str(output)}}
    def message(self,window,atom,first,second=0,third=0):
        event=Event();event.client.type=33;event.client.display=self.display;event.client.window=window;event.client.message_type=self.atom(atom);event.client.format=32
        event.client.data.l[0]=first;event.client.data.l[1]=second;event.client.data.l[2]=third
        require(self.send(self.display,window,False,0,C.byref(event)));self.flush(self.display)
    def ping(self,window):
        token=int(time.monotonic()*1000000)&0x7fffffff;atom=self.atom('_NET_WM_PING')
        self.message(window,'WM_PROTOCOLS',atom,token,window)
        deadline=time.monotonic()+1.5
        while time.monotonic()<deadline:
            while self.pending(self.display):
                event=Event();self.next(self.display,C.byref(event))
                if event.type==33 and event.client.data.l[0]==atom and event.client.data.l[1]==token and event.client.data.l[2]==window:return True
            time.sleep(.01)
        return False
    def click(self,window,info,x,y,server_input=False):
        require(0<=x<info.width and 0<=y<info.height,'Click outside owned client')
        if server_input:self.raise_window(self.display,window)
        self.focus(self.display,window,2,0);self.warp(self.display,0,window,0,0,0,0,x,y);self.sync(self.display,False)
        if server_input:
            # GTK consumes XI2 input. XTEST is confined to the private Xvfb and
            # only reached after the exact owned-dialog checks above.
            xtst=C.CDLL(ctypes.util.find_library('Xtst'));button=xtst.XTestFakeButtonEvent
            button.restype=C.c_int;button.argtypes=[P,C.c_uint,C.c_int,L]
            require(button(self.display,1,True,0),'XTEST button input unavailable');self.flush(self.display);time.sleep(.15)
            require(button(self.display,1,False,0),'XTEST button release unavailable');self.sync(self.display,False);return
        event=Event();event.button.display=self.display;event.button.window=window;event.button.root=self.root;event.button.x=x;event.button.y=y;event.button.x_root=info.x+x;event.button.y_root=info.y+y;event.button.button=1;event.button.same_screen=True
        event.button.type=4;require(self.send(self.display,window,False,1<<2,C.byref(event)));self.flush(self.display);time.sleep(.15)
        event.button.type=5;event.button.state=1<<8;require(self.send(self.display,window,False,1<<3,C.byref(event)));self.flush(self.display)
    def capture(self,window,info,output):
        image=self.get_image(self.display,window,0,0,info.width,info.height,L(-1).value,2);require(image,'Owned window capture failed')
        try:
            i=image.contents
            require(i.byte_order==0 and i.bits_per_pixel==32 and (i.red_mask,i.green_mask,i.blue_mask)==(0xff0000,0xff00,0xff),'Unsupported X11 pixel format')
            rows=[]
            for y in range(info.height):rows.append(C.string_at(i.data+y*i.bytes_per_line,info.width*4))
            raw=b''.join(rows);rgba=bytearray(len(raw));rgba[0::4]=raw[2::4];rgba[1::4]=raw[1::4];rgba[2::4]=raw[0::4];rgba[3::4]=b'\xff'*(info.width*info.height)
            region=b''.join(rgba[(y*info.width+8)*4:(y*info.width+298)*4] for y in range(36,156))
            def chunk(kind,payload):return struct.pack('!I',len(payload))+kind+payload+struct.pack('!I',zlib.crc32(kind+payload)&0xffffffff)
            scan=b''.join(b'\x00'+rgba[y*info.width*4:(y+1)*info.width*4] for y in range(info.height))
            png=b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR',struct.pack('!IIBBBBB',info.width,info.height,8,6,0,0,0))+chunk(b'IDAT',zlib.compress(scan))+chunk(b'IEND',b'')
            output.parent.mkdir(parents=True,exist_ok=True);output.write_bytes(png)
            visible=bool(any(raw[0::4]) or any(raw[1::4]) or any(raw[2::4]))
            samples=[]
            for sample_y in range(36,min(156,info.height),10):
                for sample_x in range(8,min(298,info.width),10):
                    at=(sample_y*info.width+sample_x)*4
                    samples.append((rgba[at]<<16)|(rgba[at+1]<<8)|rgba[at+2])
            return {'clientWidth':info.width,'clientHeight':info.height,'visibleContent':visible,'menuRegionHash':hashlib.sha256(region).hexdigest(),'menuRegionSamples':samples,'menuRegion':{'x':8,'y':36,'width':290,'height':120}}
        finally:self.destroy_image(image)

def stall_main(child,duration):
    require(1<=duration<=5000,'Invalid stall duration')
    libc=C.CDLL(None,use_errno=True);ptrace=libc.ptrace;ptrace.restype=C.c_long;ptrace.argtypes=[C.c_uint,C.c_int,P,P]
    attached=False
    try:
        require(ptrace(0x4206,child.pid,None,None)==0,'Parent ptrace seize refused');attached=True
        require(ptrace(0x4207,child.pid,None,None)==0,'Parent ptrace interrupt refused')
        _,status=os.waitpid(child.pid,0x40000000|os.WUNTRACED);require(os.WIFSTOPPED(status),'Owned main thread did not stop')
        time.sleep(duration/1000)
    finally:
        if attached:require(ptrace(17,child.pid,None,None)==0,'Owned main thread detach failed')

def main():
    parser=argparse.ArgumentParser();parser.add_argument('--editor',required=True);parser.add_argument('--cwd',required=True);parser.add_argument('--project',required=True);parser.add_argument('--evidence-root',required=True)
    args=parser.parse_args();image=pathlib.Path(args.editor).resolve(strict=True);evidence_root=pathlib.Path(args.evidence_root).resolve()
    require(sys.platform=='linux' and os.environ.get('DISPLAY'),'Linux X11 acceptance environment is required');require_private_display()
    parent_pid=os.getpid()
    def parent_death():
        libc=C.CDLL(None);require(libc.prctl(1,signal.SIGKILL,0,0,0)==0 and os.getppid()==parent_pid,'Parent death guard unavailable')
    child=subprocess.Popen([str(image),'--no-renderdoc',args.project],cwd=args.cwd,stdin=subprocess.DEVNULL,stdout=sys.stderr,stderr=sys.stderr,env=os.environ.copy(),preexec_fn=parent_death)
    def stop(_signal,_frame):raise KeyboardInterrupt()
    signal.signal(signal.SIGTERM,stop);signal.signal(signal.SIGINT,stop)
    try:
        print(json.dumps({'event':'ready','processId':child.pid}),flush=True)
        x=None
        while child.poll() is None:
            ready,_,_=select.select([sys.stdin],[],[],.1)
            if not ready:continue
            line=sys.stdin.readline()
            if not line:break
            request={}
            try:
                require(len(line)<=8192);request=json.loads(line);action=request['action'];parameters=request.get('args',{})
                require(child.poll() is None)
                require(pathlib.Path('/proc',str(child.pid),'exe').resolve()==image,'Owned Editor image changed')
                if action=='Kill':child.kill();print(json.dumps({'requestId':request['requestId'],'ok':True,'result':{}}),flush=True);continue
                if x is None:x=X11()
                if action=='Discard':
                    result=x.discard_scene_dialog(child.pid,evidence_root)
                    print(json.dumps({'requestId':request['requestId'],'ok':True,'result':result}),flush=True);continue
                window,info,title=x.windows(child.pid)[0]
                result={'processId':child.pid,'action':action,'responsive':x.ping(window),'window':{'Handle':window,'Title':title,'Class':'OwnedX11','Thread':child.pid,'Bounds':{'Left':info.x,'Top':info.y,'Right':info.x+info.width,'Bottom':info.y+info.height}},'observedAt':time.strftime('%Y-%m-%dT%H:%M:%S',time.gmtime())+'.%03dZ'%int(time.time()%1*1000),'processStartedAt':None}
                if action=='Inspect':
                    stat=pathlib.Path('/proc',str(child.pid),'stat').read_text();fields=stat[stat.rfind(')')+2:].split();result['cpuSeconds']=(int(fields[11])+int(fields[12]))/os.sysconf('SC_CLK_TCK')
                    for row in pathlib.Path('/proc',str(child.pid),'status').read_text().splitlines():
                        if row.startswith('VmRSS:'):result['residentBytes']=int(row.split()[1])*1024
                elif action=='ClickOwned':x.click(window,info,int(parameters['X']),int(parameters['Y']),server_input=True)
                elif action=='CaptureOwned':
                    output=pathlib.Path(parameters['Output']).resolve();require(evidence_root in output.parents and output.suffix=='.png','Capture outside validation evidence root')
                    result['capture']=x.capture(window,info,output)
                elif action=='Close':x.message(window,'WM_PROTOCOLS',x.atom('WM_DELETE_WINDOW'))
                elif action=='StallMain':stall_main(child,int(parameters['DurationMs']))
                else:raise RuntimeError('Unsupported acceptance action')
                print(json.dumps({'requestId':request['requestId'],'ok':True,'result':result}),flush=True)
            except Exception as error:
                print(json.dumps({'requestId':request.get('requestId'),'ok':False,'error':str(error)}),flush=True)
        returncode=child.poll()
        return returncode if returncode is not None and returncode>=0 else 128-returncode if returncode is not None else 1
    finally:
        if child.poll() is None:child.kill()
        child.wait()

if __name__=='__main__':
    try:sys.exit(main())
    except BaseException as error:
        if isinstance(error,SystemExit):raise
        print('Owned Linux UI driver failed: '+str(error),file=sys.stderr);sys.exit(1)
