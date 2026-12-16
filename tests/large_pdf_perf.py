from pathlib import Path
from tempfile import TemporaryDirectory
import subprocess,sys
limit=8*1024**3
target={'6':6*1024**3,'8':limit,'over':limit+1,'default':4564820696}[sys.argv[1] if len(sys.argv)>1 else 'default']
root=Path(__file__).resolve().parents[1]/'build'/'app'
with TemporaryDirectory(dir=root) as folder:
 p=Path(folder)/'large.pdf'
 with p.open('xb') as f:
  offsets=[0]
  def put(s): f.write(s.encode('ascii'))
  def obj(s):
   offsets.append(f.tell());put(f'{len(offsets)-1} 0 obj\n{s}\nendobj\n')
  put('%PDF-1.7\n');obj('<< /Type /Catalog /Pages 2 0 R >>')
  def kids(a):return ' '.join(f'{i} 0 R' for i in range(a,a+100))
  obj('<< /Type /Pages /Count 10000 /Kids ['+kids(3)+'] >>')
  for i in range(100):obj('<< /Type /Pages /Parent 2 0 R /Count 100 /Kids ['+kids(103+i*100)+'] >>')
  for i in range(10000):obj(f'<< /Type /Page /Parent {3+i//100} 0 R /MediaBox [0 0 612 792] /Resources << >> /Contents 10104 0 R >>')
  size=target-(4564820696-4352*1024**2);offsets.append(f.tell());put(f'10103 0 obj\n<< /Length {size} >>\nstream\n');f.seek(size,1);put('\nendstream\nendobj\n')
  data='0.2 0.6 0.8 rg 40 60 512 580 re f\n';obj(f'<< /Length {len(data)} >>\nstream\n{data}endstream')
  x=f.tell();put(f'xref\n0 {len(offsets)}\n0000000000 65535 f \n');
  for off in offsets[1:]:put(f'{off:010} 00000 n \n')
  put(f'trailer\n<< /Size {len(offsets)} /Root 1 0 R >>\nstartxref\n{x}\n%%EOF\n')
 print(p.stat().st_size,flush=True)
 if p.stat().st_size!=target:raise ValueError('fixture size changed')
 if target==limit:
  with p.open('ab') as extra:extra.write(b' ')
  subprocess.run([root/'preview_perf.exe',p,'overlimit'],check=True,timeout=10)
  with p.open('r+b') as extra:extra.truncate(limit)
 if target>limit:
  subprocess.run([root/'preview_perf.exe',p,'overlimit'],check=True,timeout=10)
  sys.exit(0)
 subprocess.run([root/'preview_perf.exe','tabs',p,p],check=True,timeout=45)
 for args in [[], ['full'],['stress']]:subprocess.run([root/'preview_perf.exe',p,*args],check=True,timeout=45)
