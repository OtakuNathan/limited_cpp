#!/usr/bin/env python3
import pathlib, subprocess, sys
root=pathlib.Path(__file__).resolve().parent
build=root/'build-verify'
def call(args): return subprocess.run(args,text=True,stdout=subprocess.PIPE,stderr=subprocess.STDOUT)
for args in [['cmake','-S',str(root),'-B',str(build),'-G','Ninja'],['cmake','--build',str(build),'--target','good'],[str(build/'good')]]:
    r=call(args)
    if r.returncode: sys.exit(r.stdout or f'Failed: {args}')
print('PASS good: CMake build and executable')
expected={'ref':'001','alias':'001','deduced':'001','capture':'003','mutex':'002','shared':'002','move':'004','cv':'002','atomic':'002','return':'001','template':'001'}
for case,rule in expected.items():
    r=call(['cmake','--build',str(build),'--target','bad_'+case])
    if r.returncode==0 or f'error: [LCPP{rule}]' not in r.stdout:
        sys.exit(f'FAIL {case}: {r.returncode}\n{r.stdout}')
    print(f'PASS {case}: blocked with LCPP{rule}')
print(f'All {1+len(expected)} acceptance cases passed.')
