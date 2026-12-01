from pathlib import Path
import os,sys,subprocess,tempfile,json
ROOT=Path('/home/yttan/project/zkGPT/zkGPT-main/zkGPT-work');os.chdir(ROOT)
B=Path(sys.argv[1]).resolve()
S=Path(tempfile.mkdtemp(prefix='native-gkr-tests-',dir=B.parent))
ENV={k:v for k,v in os.environ.items() if not k.startswith(('ZKGPT_','R7_'))};runs=[]
if 'ZKGPT_SMALL_OPENING_PROTOCOL' in os.environ:
 ENV['ZKGPT_SMALL_OPENING_PROTOCOL']=os.environ['ZKGPT_SMALL_OPENING_PROTOCOL']
for kind,ns in [('matrix',[1,2]),('native',[4]),('fconn',[2])]:
 for n in ns:
  proof=S/f'{kind}-{n}.proof'
  for role in ['prove','verify']:
   args=[str(B),role,kind,str(n),str(proof),'none']
   with (S/f'{kind}-{n}-{role}.log').open('x') as f:p=subprocess.run(args,stdout=f,stderr=subprocess.STDOUT,env=ENV)
   runs.append({'command':args,'exit':p.returncode});assert p.returncode==0,args
print('PASS Native masked source-authenticated zero/one/multiround fixtures',len(runs))

for mode in ('grouped', 'grouped_sparse', 'grouped_lut', 'auto'):
 proof=S/f'fconn-{mode}.proof'
 for role in ('prove', 'verify'):
  args=[str(B),role,'fconn','4',str(proof),'none']
  with (S/f'fconn-{mode}-{role}.log').open('x') as f:
   p=subprocess.run(args,stdout=f,stderr=subprocess.STDOUT,env=dict(ENV,ZKGPT_R7_MATRIX_CONTRACTION=mode))
  runs.append({'command':args,'mode':mode,'exit':p.returncode})
  assert p.returncode==0,args

negative_cases = (
 ('wrong-source', 'source', (), 'grouped_lut', None),
 ('wrong-factor-claim', 'carry', (), 'grouped_lut', None),
 ('changed-coefficients', 'none', ('/matrix/u/masked/round/0/coefficients',), 'grouped_lut', 'ATTACK_REACHED'),
 ('changed-endpoint', 'none', ('/matrix/u/endpoint/0/commitment',), 'grouped_lut', 'ATTACK_REACHED'),
 ('unknown-mode', 'none', (), 'typo', 'unknown ZKGPT_R7_MATRIX_CONTRACTION'),
)
for name, fault, alteration, mode, milestone in negative_cases:
 proof=S/f'{name}.proof'
 args=[str(B),'prove','fconn','4',str(proof),fault,*alteration]
 env=dict(ENV,ZKGPT_R7_MATRIX_CONTRACTION=mode)
 log=S/f'{name}-prove.log'
 with log.open('x') as f:
  result=subprocess.run(args,stdout=f,stderr=subprocess.STDOUT,env=env)
 runs.append({'command':args,'case':name,'mode':mode,'exit':result.returncode})
 if milestone:
  assert milestone in log.read_text(),(name,log)
 if result.returncode==0:
  args=[str(B),'verify','fconn','4',str(proof),fault]
  with (S/f'{name}-verify.log').open('x') as f:
   result=subprocess.run(args,stdout=f,stderr=subprocess.STDOUT,env=env)
  runs.append({'command':args,'case':name,'mode':mode,'exit':result.returncode})
 assert result.returncode!=0,(name,log)
(S/'RESULT.json').write_text(json.dumps({'success':True,'runs':runs},indent=2))
print('PASS FCONN single Matrix contraction modes',S)
