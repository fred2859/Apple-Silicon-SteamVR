"""Explicit project-local driver registry management, no automatic activation."""
import argparse,json,sys
from pathlib import Path
from registry import Registry
def main():
    ap=argparse.ArgumentParser(description=__doc__)
    subs=ap.add_subparsers(dest='action',required=True)
    subs.add_parser('list')
    reg=subs.add_parser('register');reg.add_argument('package',type=Path);reg.add_argument('--revision',type=int,required=True)
    for name in ('enable','disable','resolve','run-fixture'):
        s=subs.add_parser(name);s.add_argument('name');s.add_argument('--revision',type=int,required=True)
    args=ap.parse_args()
    try:
        r=Registry(Path(__file__).resolve().parent/'registry')
        if args.action=='list':result=r.list()
        elif args.action=='register':result=r.register(args.package,args.revision)
        elif args.action in ('enable','disable'):result=r.enable(args.name,args.action=='enable',args.revision)
        elif args.action=='resolve':result=r.resolve(args.name,args.revision)
        else:result=r.run_fixture(args.name,args.revision)
    except Exception as e:
        print(json.dumps({'ok':False,'error':str(e)}),file=sys.stderr)
        return 2
    print(json.dumps({'ok':True,'result':result},indent=2));return 0
if __name__=='__main__':sys.exit(main())
