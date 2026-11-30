from pathlib import Path
import os,sys,subprocess,tempfile,json
ROOT=Path('/home/yttan/project/zkGPT/zkGPT-main/zkGPT-work');os.chdir(ROOT)
B=Path(sys.argv[1]).resolve()
S=Path(tempfile.mkdtemp(prefix='native-gkr-tests-',dir=B.parent))
ENV={k:v for k,v in os.environ.items() if not k.startswith(('ZKGPT_','R7_'))};runs=[]
for kind,ns in [('matrix',[1,2]),('native',[4]),('fconn',[2])]:
 for n in ns:
  proof=S/f'{kind}-{n}.proof'
  for role in ['prove','verify']:
   args=[str(B),role,kind,str(n),str(proof),'none']
   with (S/f'{kind}-{n}-{role}.log').open('x') as f:p=subprocess.run(args,stdout=f,stderr=subprocess.STDOUT,env=ENV)
   runs.append({'command':args,'exit':p.returncode});assert p.returncode==0,args
(S/'RESULT.json').write_text(json.dumps({'success':True,'runs':runs},indent=2))
print('PASS Native masked source-authenticated zero/one/multiround fixtures',len(runs))
