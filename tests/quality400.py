from pathlib import Path
import numpy as np, tempfile,os,subprocess,pymupdf as pdf,random
from PIL import Image,ImageDraw,ImageFont
root=Path('build/app').resolve()
with tempfile.TemporaryDirectory(dir=root) as t:
 for name in ['line','noise']:
  im=Image.new('RGB',(6400,8000),'white');g=ImageDraw.Draw(im);r=random.Random(42)
  if name=='noise':
   for y in range(0,8000,100):im.paste(Image.frombytes('RGB',(6400,100),r.randbytes(6400*100*3)),(0,y))
  else:
   font=ImageFont.truetype('arial.ttf',18)
   for y in range(0,2400,60):
    for x in range(0,4800,200):
     g.text((x+4,y+3),'A-08   12.5 ±0.03',font=font,fill='black');g.line((x,y+32,x+192,y+47),'black',width=1+y//60%3)
  jpg=Path(t)/'scan.jpg';im.save(jpg,quality=90);im.close();d=pdf.open();p=d.new_page(width=800,height=1000);p.insert_image(p.rect,filename=str(jpg));path=Path(t)/(name+'.pdf');d.save(path);d.close();a=[]
  for exe in ['preview_reference.exe','quality400.exe']:
   out=subprocess.check_output([root/exe,path,'400'],cwd=t,env=dict(os.environ,LPDF_COMPARE_TILES='1'));print(out.decode().split('scale=')[-1].strip());a.append(np.stack([np.fromfile(Path(t)/f'tile-{i}.bgra',np.uint8).reshape(768,768,4)[:,:,:3] for i in range(8)]))
  z=np.abs(a[0].astype('f')-a[1]);m=z.max(3);ink=a[0].min(3)<210
  print(name,'MAE',z.mean(),'PSNR',10*np.log10(255**2/(z*z).mean()),'gt16%',100*(m>16).mean(),'gt32%',100*(m>32).mean(),'inkMAE',z[ink].mean(),'inkgt32%',100*(m[ink]>32).mean(),'max',m.max())
