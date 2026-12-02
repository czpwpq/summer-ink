"""Batch JPEG copies for Summer Ink; never overwrite originals or prior outputs."""
from pathlib import Path
from dataclasses import dataclass
import argparse,io,os,threading,queue,sys,hashlib
from PIL import Image,ImageOps,ImageCms
try:
 from pillow_heif import register_heif_opener
 register_heif_opener(thumbnails=False)
 HEIF=True
except ImportError:HEIF=False
EXT={'.jpg','.jpeg','.png','.webp','.bmp','.tif','.tiff'}|({'.heic','.heif'} if HEIF else set())
PRESETS={'图库推荐 · 长边1536，保留比例':None,'竖屏照片 · 552 × 768':(552,768),'横屏照片 · 768 × 552':(768,552),'日历照片区域 · 552 × 584':(552,584),'紧凑日历照片区域 · 552 × 640':(552,640)}
@dataclass(frozen=True)
class Options:
 preset:str='图库推荐 · 长边1536，保留比例'
 fit:str='contain'
 quality:int=85
 edge:int=1536
 recursive:bool=True

def candidates(source,destination,recursive=True):
 source=Path(source).resolve();destination=Path(destination).resolve()
 if not source.is_dir():raise ValueError('请选择有效的输入文件夹')
 if source==destination:raise ValueError('输入与输出文件夹必须不同，原图会保留')
 files=[]
 for current,dirs,names in os.walk(source,followlinks=False):
  dirs[:]=[n for n in sorted(dirs) if not (Path(current)/n).is_symlink() and (Path(current)/n).resolve()!=destination] if recursive else []
  for name in sorted(names):
   p=Path(current)/name
   if p.suffix.lower() in EXT and not p.is_symlink() and p.is_file():files.append(p)
 return source,destination,files

def convert(source,destination,options):
 if not 50<=options.quality<=95 or not 256<=options.edge<=8192 or options.preset not in PRESETS or options.fit not in ('cover','contain'):raise ValueError('压缩参数无效')
 if destination.exists():return None
 with Image.open(source) as opened:
  image=ImageOps.exif_transpose(opened)
  if image.mode in ('RGBA','LA') or 'transparency' in image.info:
   rgba=image.convert('RGBA');background=Image.new('RGB',image.size,'white');background.paste(rgba,mask=rgba.getchannel('A'));image=background
  else:image=image.convert('RGB')
  profile=opened.info.get('icc_profile')
  if profile:
   try:image=ImageCms.profileToProfile(image,ImageCms.ImageCmsProfile(io.BytesIO(profile)),ImageCms.createProfile('sRGB'),outputMode='RGB')
   except (OSError,ValueError,ImageCms.PyCMSError):pass
  size=PRESETS[options.preset]
  if size:
   image=ImageOps.fit(image,size,Image.Resampling.LANCZOS) if options.fit=='cover' else ImageOps.pad(image,size,method=Image.Resampling.LANCZOS,color='white')
  else:image.thumbnail((options.edge,options.edge),Image.Resampling.LANCZOS)
  body=io.BytesIO();image.save(body,'JPEG',quality=options.quality,optimize=True,progressive=False,exif=b'');data=body.getvalue();dimensions=image.size
 destination.parent.mkdir(parents=True,exist_ok=True)
 try:stream=destination.open('xb')
 except FileExistsError:return None
 try:
  with stream:stream.write(data)
 except BaseException:
  destination.unlink(missing_ok=True);raise
 return len(data),dimensions

def collect_inputs(inputs,destination,recursive=True):
 destination=Path(destination).resolve();roots=[]
 for raw in inputs:
  p=Path(raw).expanduser()
  if p.is_symlink():continue
  p=p.resolve()
  if p==destination:raise ValueError('输出目录不能与拖入的目录相同')
  if destination in p.parents:continue
  if p.is_dir() or (p.is_file() and p.suffix.lower() in EXT):roots.append(p)
 if not roots:return []
 try:base=Path(os.path.commonpath([str(p.parent) for p in roots]))
 except ValueError:base=None
 files=[];seen=set()
 for root in roots:
  entries=candidates(root,destination,recursive)[2] if root.is_dir() else [root]
  for source in entries:
   key=os.path.normcase(str(source.resolve()))
   if key in seen:continue
   seen.add(key)
   relative=source.relative_to(base) if base else Path(root.parent.name+'-'+hashlib.sha256(str(root.parent).encode()).hexdigest()[:8])/source.relative_to(root.parent)
   files.append((source,relative))
 return files

def process_entries(files,destination,options,notify=None,cancel=None):
 destination=Path(destination).resolve()
 result=dict(total=len(files),converted=0,skipped=0,failed=0,input_bytes=0,output_bytes=0,cancelled=False)
 notify=notify or (lambda *args:None);notify('scan',len(files))
 for i,(p,relative) in enumerate(files):
  if cancel and cancel.is_set():result['cancelled']=True;break
  target=destination/relative.parent/(relative.name+'.jpg')
  try:
   original=p.stat().st_size;converted=convert(p,target,options)
   if converted is None:result['skipped']+=1;status='已存在，跳过'
   else:result['converted']+=1;result['input_bytes']+=original;result['output_bytes']+=converted[0];status=f'已处理 {converted[1][0]}×{converted[1][1]}'
  except Exception as e:result['failed']+=1;status='失败：'+str(e)
  notify('progress',i+1,len(files),str(relative),status)
 notify('done',result);return result

def batch_inputs(inputs,destination,options=Options(),notify=None,cancel=None):
 return process_entries(collect_inputs(inputs,destination,options.recursive),destination,options,notify,cancel)

def batch(source,destination,options=Options(),notify=None,cancel=None):
 source,destination,files=candidates(source,destination,options.recursive)
 return process_entries([(p,p.relative_to(source)) for p in files],destination,options,notify,cancel)

def gui(initial_paths=None):
 import tkinter as tk
 from tkinter import ttk,filedialog,messagebox
 from tkinterdnd2 import TkinterDnD,DND_FILES
 root=TkinterDnD.Tk();root.title('夏日墨笺 · 图片拖放批量转换 1.1');root.geometry('820x820');root.minsize(740,720)
 style=ttk.Style(root);style.theme_use('clam');style.configure('TLabel',font=('Microsoft YaHei UI',10));style.configure('TButton',font=('Microsoft YaHei UI',10),padding=7)
 wrap=ttk.Frame(root,padding=22);wrap.pack(fill='both',expand=True)
 ttk.Label(wrap,text='把大照片，轻装放进墨水屏。',font=('Microsoft YaHei UI',19,'bold')).pack(anchor='w')
 ttk.Label(wrap,text='输出普通 JPEG 副本，保留分类目录；原图和已有输出均不覆盖。',foreground='#556b65').pack(anchor='w',pady=(6,16))
 inputs=[];input_keys=set();dst=tk.StringVar();preset=tk.StringVar(value=next(iter(PRESETS)));fit=tk.StringVar(value='完整保留 · 白色留边');quality=tk.IntVar(value=85);recursive=tk.BooleanVar(value=True);state=tk.StringVar(value='把照片拖入上方区域，即可开始批量转换。');events=queue.Queue();stop=threading.Event();running=False
 drop=tk.Frame(wrap,bg='#e7f1ed',highlightbackground='#2d7764',highlightthickness=2);drop.pack(fill='x',pady=(0,10))
 drop_title=tk.Label(drop,text='＋  把图片拖到这里',font=('Microsoft YaHei UI',17,'bold'),bg='#e7f1ed',fg='#245d4c');drop_title.pack(pady=(14,3))
 drop_sub=tk.Label(drop,text='支持一次拖入多张图片，也可拖入整个文件夹',bg='#e7f1ed',fg='#4e6e63');drop_sub.pack(pady=(0,10))
 listing=tk.Listbox(drop,height=4,bg='white',relief='flat',font=('Microsoft YaHei UI',9),selectmode='extended');listing.pack(fill='x',padx=12,pady=(0,10))
 added=tk.StringVar(value='尚未添加照片');ttk.Label(wrap,textvariable=added).pack(anchor='w')
 buttons=ttk.Frame(wrap);buttons.pack(fill='x',pady=(5,10))
 def add(paths):
  if running:state.set('正在转换，请完成或停止后再添加照片。');return
  count=0
  for raw in paths:
   path=Path(raw).expanduser()
   if path.is_symlink():continue
   path=path.resolve();key=os.path.normcase(str(path))
   if key in input_keys or not (path.is_dir() or (path.is_file() and path.suffix.lower() in EXT)):continue
   input_keys.add(key);inputs.append(path);listing.insert('end',str(path));count+=1
  added.set(f'已添加 {len(inputs)} 个文件 / 文件夹（重复照片只转换一次）')
  if count and not dst.get():
   first=inputs[0];dst.set(str(first.parent/(first.name+'-压缩副本' if first.is_dir() else '墨水屏压缩副本')))
  state.set(f'新增 {count} 项。可继续拖入，或点击开始批量转换。')
 def dropped(event):
  add(root.tk.splitlist(event.data));return 'copy'
 for widget in (root,drop,drop_title,drop_sub,listing):widget.drop_target_register(DND_FILES);widget.dnd_bind('<<Drop>>',dropped)
 def remove():
  if running:return
  for i in reversed(listing.curselection()):input_keys.discard(os.path.normcase(str(inputs[i])));inputs.pop(i);listing.delete(i)
  added.set(f'已添加 {len(inputs)} 个文件 / 文件夹')
 def clear():
  if running:return
  inputs.clear();input_keys.clear();listing.delete(0,'end');added.set('尚未添加照片')
 ttk.Button(buttons,text='添加图片…',command=lambda:add(filedialog.askopenfilenames(parent=root,filetypes=[('图片','*.jpg *.jpeg *.png *.webp *.bmp *.tif *.tiff *.heic *.heif')]))).pack(side='left')
 ttk.Button(buttons,text='添加文件夹…',command=lambda:add([x] if (x:=filedialog.askdirectory(parent=root)) else [])).pack(side='left',padx=6)
 ttk.Button(buttons,text='移除选中',command=remove).pack(side='left');ttk.Button(buttons,text='清空列表',command=clear).pack(side='left',padx=6)
 fields=ttk.Frame(wrap);fields.pack(fill='x');fields.columnconfigure(1,weight=1)
 ttk.Label(fields,text='输出副本').grid(row=0,column=0,sticky='w',padx=(0,10),pady=5);ttk.Entry(fields,textvariable=dst).grid(row=0,column=1,sticky='ew',pady=5)
 def choose_output():
  path=filedialog.askdirectory(parent=root)
  if path:dst.set(path)
 ttk.Button(fields,text='更改位置…',command=choose_output).grid(row=0,column=2,padx=(10,0))
 ttk.Label(fields,text='尺寸预设').grid(row=2,column=0,sticky='w',pady=8);presets=ttk.Combobox(fields,textvariable=preset,values=list(PRESETS),state='readonly');presets.grid(row=2,column=1,columnspan=2,sticky='ew',pady=8)
 ttk.Label(fields,text='固定尺寸适配').grid(row=3,column=0,sticky='w',pady=5);fits=ttk.Combobox(fields,textvariable=fit,values=['完整保留 · 白色留边','铺满画面 · 居中裁切'],state='disabled');fits.grid(row=3,column=1,columnspan=2,sticky='ew',pady=5)
 def hint(*args):fits.configure(state='readonly' if PRESETS[preset.get()] else 'disabled')
 preset.trace_add('write',hint)
 line=ttk.Frame(wrap);line.pack(fill='x',pady=10);ttk.Label(line,text='JPEG 质量').pack(side='left');ttk.Spinbox(line,from_=50,to=95,textvariable=quality,width=5).pack(side='left',padx=10);ttk.Label(line,text='85 推荐 · 数值越高文件通常越大').pack(side='left');ttk.Checkbutton(line,text='包含子文件夹',variable=recursive).pack(side='right')
 ttk.Label(wrap,text='图库推荐保留比例，长边不超过1536像素，小图不放大；固定尺寸会按选择缩放或裁切。\n日历区域预设只处理照片，不添加日期。图片仍保留彩色，四色转换由现有图库完成。',foreground='#556b65',wraplength=720).pack(anchor='w',pady=(0,12))
 controls=ttk.Frame(wrap);controls.pack(fill='x');bar=ttk.Progressbar(wrap);bar.pack(fill='x',pady=(12,5));ttk.Label(wrap,textvariable=state,wraplength=720).pack(anchor='w')
 log=tk.Text(wrap,height=9,wrap='word',font=('Microsoft YaHei UI',9),state='disabled');log.pack(fill='both',expand=True,pady=(8,0))
 def append(text):
  log.configure(state='normal');log.insert('end',text+'\n')
  if int(log.index('end-1c').split('.')[0])>300:log.delete('1.0','50.0')
  log.see('end');log.configure(state='disabled')
 def finish():
  nonlocal running
  running=False;start.configure(state='normal');cancel_button.configure(state='disabled')
 def work(a,b,options):
  try:batch_inputs(a,b,options,lambda *e:events.put(e),stop)
  except Exception as e:events.put(('error',str(e)))
 def start_work():
  nonlocal running
  try:
   if not inputs:raise ValueError('先拖入图片，或点击添加图片')
   if not dst.get().strip():raise ValueError('请选择输出位置')
   if not 50<=quality.get()<=95:raise ValueError('质量范围为50–95')
   a=list(inputs);b=Path(dst.get()).resolve()
   if b in a:raise ValueError('输出目录不能与拖入的目录相同')
   options=Options(preset.get(),'cover' if fit.get().startswith('铺满') else 'contain',quality.get(),recursive=recursive.get())
  except (ValueError,tk.TclError) as e:messagebox.showerror('请检查设置',str(e),parent=root);return
  running=True;stop.clear();start.configure(state='disabled');cancel_button.configure(state='normal');state.set('正在扫描照片目录…');bar.configure(value=0);threading.Thread(target=work,args=(a,b,options),daemon=True).start()
 start=ttk.Button(controls,text='开始批量压缩',command=start_work);start.pack(side='left');cancel_button=ttk.Button(controls,text='停止',state='disabled',command=lambda:(stop.set(),state.set('当前图片处理完成后停止…')));cancel_button.pack(side='left',padx=8)
 def pump():
  for _ in range(150):
   try:event=events.get_nowait()
   except queue.Empty:break
   if event[0]=='scan':bar.configure(maximum=max(1,event[1]));state.set(f'共找到 {event[1]} 张照片，正在处理…')
   elif event[0]=='progress':bar.configure(value=event[1]);state.set(f'{event[1]} / {event[2]} · {event[3]}');append(event[4]+' · '+event[3])
   elif event[0]=='error':finish();state.set('处理失败：'+event[1]);messagebox.showerror('处理失败',event[1],parent=root)
   elif event[0]=='done':
    finish();r=event[1];a=r['input_bytes']/1048576;b=r['output_bytes']/1048576;text=('已停止' if r['cancelled'] else '已完成')+f"：成功 {r['converted']}，跳过 {r['skipped']}，失败 {r['failed']}；处理文件 {a:.1f} MB → {b:.1f} MB。";state.set(text);append(text)
  root.after(100,pump)
 def close():
  if running:stop.set();messagebox.showinfo('正在停止','请等待当前图片处理完成，再关闭窗口。',parent=root)
  else:root.destroy()
 root.protocol('WM_DELETE_WINDOW',close)
 if initial_paths:add(initial_paths)
 pump();root.mainloop()

def main():
 if len(sys.argv)==1:gui();return
 if not any(a.startswith('--') for a in sys.argv[1:]) and ((len(sys.argv)==2 and Path(sys.argv[1]).exists()) or all(Path(a).is_file() for a in sys.argv[1:])):gui(sys.argv[1:]);return
 p=argparse.ArgumentParser(description='夏日墨笺相册批量压缩，保留原图与分类目录');p.add_argument('source',type=Path);p.add_argument('destination',type=Path);p.add_argument('--preset',choices=['gallery','portrait','landscape','calendar','compact'],default='gallery');p.add_argument('--fit',choices=['cover','contain'],default='contain');p.add_argument('--quality',type=int,default=85);p.add_argument('--edge',type=int,default=1536);p.add_argument('--no-recursive',action='store_true');a=p.parse_args();preset=list(PRESETS)[['gallery','portrait','landscape','calendar','compact'].index(a.preset)]
 try:r=batch(a.source,a.destination,Options(preset,a.fit,a.quality,a.edge,not a.no_recursive),lambda *e:print(e,flush=True))
 except ValueError as e:p.error(str(e))
 return 1 if r['failed'] else 0
if __name__=='__main__':sys.exit(main())
