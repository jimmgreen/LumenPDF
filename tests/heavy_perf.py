from pathlib import Path
import sys,subprocess,tempfile,pymupdf as pdf
from PIL import Image,ImageDraw
root=Path(__file__).resolve().parents[1]/'build'/'app'
with tempfile.TemporaryDirectory(dir=root) as temp:
 for case in ['jpeg','flate','cad','notes','noise','dense']:
  if len(sys.argv)>1 and case not in sys.argv[1:]:continue
  d=pdf.open();p=d.new_page(width=800,height=1000);path=Path(temp)/(case+'.pdf')
  if case in ['jpeg','flate']:
   im=Image.new('RGB',(6400,8000),'white');g=ImageDraw.Draw(im)
   for y in range(20,7980,40):g.line((20,y,6380,y+15),fill='navy',width=5)
   f=path.with_suffix('.jpg' if case=='jpeg' else '.png');im.save(f);im.close();p.insert_image(p.rect,filename=str(f))
  elif case=='noise':
   import random
   rng=random.Random(42);im=Image.new('RGB',(6400,8000))
   for y in range(0,8000,100):im.paste(Image.frombytes('RGB',(6400,100),rng.randbytes(6400*100*3)),(0,y))
   f=path.with_suffix('.jpg');im.save(f,quality=90);im.close();p.insert_image(p.rect,filename=str(f))
  elif case=='cad':
   x=d.get_new_xref();d.update_object(x,'<<>>');d.update_stream(x,('0.2 w 0 .25 .45 RG\n'+''.join(f'{i%760} {i//760*6} m {i%760+12} {i//760*6+4} l S\n' for i in range(120000))).encode());p.set_contents(x)
  elif case=='dense':
   refs=[]
   for i in range(10000):
    x,y=i%100*8,i//100*10;ref=d.get_new_xref();refs.append(f'{ref} 0 R')
    d.update_object(ref,f'<< /Type /Annot /Subtype /Square /Rect [{x} {y} {x+6} {y+8}] /C [1 0 0] >>')
   d.xref_set_key(p.xref,'Annots','['+' '.join(refs)+']')
  else:
   for i in range(2000):p.add_rect_annot(pdf.Rect(i%50*15,i//50%40*22,i%50*15+10,i//50%40*22+15))
  d.save(path,deflate=True);d.close();print(case,flush=True);subprocess.run([root/'preview_perf.exe',path],check=True,timeout=30)
  if '--compare' in sys.argv:
   import os
   from PIL import ImageChops
   results=[]
   for exe in ['preview_reference.exe','preview_perf.exe']:
    subprocess.run([root/exe,path,'400'],cwd=temp,check=True,env=dict(os.environ,LPDF_COMPARE_TILES='1'))
    results.append([(Path(temp)/f'tile-{i}.bgra').read_bytes() for i in range(9)])
   for i,(a,b) in enumerate(zip(*results)):
    if len(a)!=len(b):raise ValueError('size mismatch')
    if a==b:print(i,'identical');continue
    shape=next((x,y) for x in range(768,771) for y in range(768,771) if x*y*4==len(a))
    diff=ImageChops.difference(Image.frombytes('RGBA',shape,a),Image.frombytes('RGBA',shape,b))
    mask=Image.new('L',shape)
    for channel in diff.split():mask=ImageChops.lighter(mask,channel)
    print(i,shape,'changed',shape[0]*shape[1]-mask.histogram()[0],'max',mask.getextrema()[1],'box',mask.getbbox())
   if results[0]!=results[1]:raise SystemExit(14)
   continue
  if '--zoom' in sys.argv:
   for mode in (['annotations'] if case=='dense' else ['400','800']):
    subprocess.run([root/'preview_perf.exe',path,mode],check=True,timeout=40)
   continue
  subprocess.run([root/'preview_perf.exe',path,'reuse'],check=True,timeout=30)
  if case in ('cad','jpeg') and '--gui' in sys.argv:
   import os
   env=dict(os.environ,LPDF_VECTOR_TRACE='1',LPDF_TAB_TRACE='1',LPDF_SMOKE_SIZE='1600x1300',LPDF_SMOKE_TIMEOUT='7')
   for name in ('vector-draw.txt','tab-trace.txt'):(Path(temp)/name).unlink(missing_ok=True)
   subprocess.run([root/'LumenPDF.exe','--smoke',path],cwd=temp,env=env,timeout=20,check=True)
   trace=(Path(temp)/'vector-draw.txt').read_text();print(trace,flush=True)
   states=[line.split()[-1] for line in trace.splitlines()]
   used='vector-preview ' in (Path(temp)/'tab-trace.txt').read_text()
   if case=='cad' and (not used or states[:2]!=['cover','tiles']):raise RuntimeError('CAD handoff missing')
   if case=='jpeg' and (used or 'tiles' not in states):raise RuntimeError('ordinary page regression')
   print((Path(temp)/'tab-trace.txt').read_text(),flush=True)
  if case=='cad':
   for args in [['progressive'],['progressive'],[],[],['progressive']]:subprocess.run([root/'preview_perf.exe',path,*args],check=True,timeout=30)
