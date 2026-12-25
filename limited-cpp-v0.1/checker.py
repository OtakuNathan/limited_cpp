#!/usr/bin/env python3
"""Limited C++ v0.1: Clang AST gate. No regex scanning of source types."""
import argparse, os, pathlib, re, subprocess, sys
from clang import cindex as c

K=c.CursorKind; T=c.TypeKind
REFS={T.LVALUEREFERENCE,T.RVALUEREFERENCE}
FORBIDDEN = re.compile(r'\bstd::(?:(?:__\w+|__\d+)::)*(?:mutex|recursive_mutex|timed_mutex|recursive_timed_mutex|shared_mutex|shared_timed_mutex|condition_variable(?:_any)?|thread|jthread|atomic(?:_flag|_ref)?|shared_ptr|weak_ptr|lock_guard|unique_lock|scoped_lock|shared_lock|once_flag|future|shared_future|promise|packaged_task)\b')
FUNCTIONS = re.compile(r'^(?:std::(?:(?:__\w+|__\d+)::)*(?:atomic_\w+|call_once|async)|pthread_(?:mutex|cond|rwlock|spin|create|join)\w*)$')
DECLS={K.PARM_DECL,K.VAR_DECL,K.FIELD_DECL,K.TYPEDEF_DECL,K.TYPE_ALIAS_DECL,K.FUNCTION_DECL,K.CXX_METHOD,K.FUNCTION_TEMPLATE,K.CONSTRUCTOR,K.CONVERSION_FUNCTION}

def qual(cur):
    parts=[]
    while cur is not None and cur.kind != K.TRANSLATION_UNIT:
        if cur.spelling: parts.append(cur.spelling)
        cur=cur.semantic_parent
    return '::'.join(reversed(parts))

def in_scope(path, roots):
    if not path: return False
    p=pathlib.Path(path).resolve()
    return any(p==r or r in p.parents for r in roots)

def valid_special_parameter(cur):
    if cur.kind != K.PARM_DECL: return False
    p=cur.semantic_parent
    if p is None: return False
    if p.kind==K.CONSTRUCTOR: return p.is_copy_constructor() or p.is_move_constructor()
    if p.kind==K.CXX_METHOD:
        return (getattr(p,'is_copy_assignment_operator_method',lambda:False)() or getattr(p,'is_move_assignment_operator_method',lambda:False)())
    return False

def type_names(t):
    if t.kind == T.INVALID: return ''
    return t.spelling+' '+t.get_canonical().spelling

def run(file, args, roots, trusted):
    idx=c.Index.create()
    tu=idx.parse(str(file),args=args)
    # Failure of the parser is a failure of the gate, not a passing check.
    errors=[str(d) for d in tu.diagnostics if d.severity >= c.Diagnostic.Error]
    if errors:
        for err in errors: print('limited-cpp: parse error: '+err,file=sys.stderr)
        return 2
    seen=set()
    def report(cur, rule, detail):
        l=cur.location; key=(str(l.file),l.line,l.column,rule)
        if key not in seen:
            seen.add(key); print(f'{l.file}:{l.line}:{l.column}: error: [{rule}] {detail}',file=sys.stderr)
    def visit(cur):
        loc=cur.location; p=str(loc.file) if loc.file else None
        if cur.kind!=K.TRANSLATION_UNIT and (not in_scope(p,roots) or in_scope(p,trusted)):
            return
        if cur.kind in DECLS:
            typ=cur.type
            if cur.kind in {K.FUNCTION_DECL,K.CXX_METHOD,K.FUNCTION_TEMPLATE,K.CONVERSION_FUNCTION}:
                typ=cur.result_type
            elif cur.kind in {K.TYPEDEF_DECL,K.TYPE_ALIAS_DECL}:
                typ=cur.underlying_typedef_type
            if typ.kind!=T.INVALID and typ.get_canonical().kind in REFS and not valid_special_parameter(cur):
                # C++ assignment operator must return T& in standard convention,
                # but our profile does NOT exempt return references.
                report(cur,'LCPP001','business reference type is forbidden; use a value or Lease')
            if FORBIDDEN.search(type_names(typ)):
                report(cur,'LCPP002','forbidden ownership/synchronization type; use Lease or FF')
        if cur.kind in {K.CALL_EXPR,K.DECL_REF_EXPR,K.TYPE_REF,K.TEMPLATE_REF,K.MEMBER_REF_EXPR}:
            ref=cur.referenced
            names=type_names(cur.type)
            if ref is not None:
                names+=' '+qual(ref)
                if FUNCTIONS.match(qual(ref)):
                    report(cur,'LCPP002','forbidden direct synchronization function; use FF')
            if FORBIDDEN.search(names):
                report(cur,'LCPP002','forbidden ownership/synchronization API; use Lease or FF')
        if cur.kind==K.LAMBDA_EXPR:
            # Narrow, intentionally conservative capture-list rule; not a C++ parser.
            ts=[t.spelling for t in cur.get_tokens()]
            if ts and ts[0]=='[':
                depth=0
                for tok in ts[1:]:
                    if tok in {'(','{','['}: depth+=1
                    if tok==']' and depth==0: break
                    if tok in {')','}',']'}: depth-=1
                    if tok=='&' and depth==0:
                        report(cur,'LCPP003','reference lambda captures are forbidden'); break
        if cur.kind==K.CONSTRUCTOR and cur.is_move_constructor():
            # v0.1 checks explicit unconditional noexcept; no claim about body effects.
            spec=cur.exception_specification_kind
            if spec!=c.ExceptionSpecificationKind.BASIC_NOEXCEPT:
                report(cur,'LCPP004','move constructor must explicitly declare unconditional noexcept')
        for child in cur.get_children(): visit(child)
    visit(tu.cursor)
    return 1 if seen else 0

def includes(compiler):
    r=subprocess.run([compiler,'-x','c++','-E','-v','-'],input='',text=True,capture_output=True,check=True)
    active=False; out=[]
    for line in r.stderr.splitlines():
        if 'search starts here:' in line: active=True; continue
        if 'End of search list.' in line: break
        if active:
            path=line.strip().removesuffix(' (framework directory)')
            if pathlib.Path(path).is_dir(): out.extend(['-isystem',path])
    return out

def launch_args(command):
    if len(command)<2: raise ValueError('missing compiler command')
    compiler=command[0]; flags=[]; sources=[]; it=iter(command[1:])
    for a in it:
        if a in {'-o','-MF','-MT','-MQ','-MJ','--serialize-diagnostics'}: next(it); continue
        if a in {'-c','-MD','-MMD','-MP','-MG','-M','-MM'}: continue
        if a.startswith('@'): raise ValueError('response files not supported by MVP; refusing unchecked compilation')
        if a.startswith('-') and (a.startswith(('-MF','-MT','-MQ','-MJ'))): continue
        # Preserve flag-value pairs for compiler include/define/sysroot options.
        if a in {'-I','-D','-U','-isystem','-iquote','-include','-imacros','-isysroot','--sysroot','-x','-idirafter','-target'}:
            flags.extend([a,next(it)]); continue
        if not a.startswith('-') and pathlib.Path(a).suffix.lower() in {'.cc','.cpp','.cxx','.c++','.c'}:
            sources.append(a); continue
        flags.append(a)
    if len(sources)!=1: raise ValueError('expected exactly one C/C++ source; refusing unchecked compilation')
    return sources[0], flags+includes(compiler)

def main():
    p=argparse.ArgumentParser(); p.add_argument('--root',action='append',required=True); p.add_argument('--trusted',action='append',default=[]); p.add_argument('--libclang',default=os.environ.get('LIBCLANG_FILE')); p.add_argument('--launch',action='store_true'); p.add_argument('rest',nargs=argparse.REMAINDER); conf=p.parse_args()
    args=conf.rest[1:] if conf.rest and conf.rest[0]=='--' else conf.rest
    if conf.libclang: c.Config.set_library_file(conf.libclang)
    roots=[pathlib.Path(r).resolve() for r in conf.root]; trusted=[pathlib.Path(r).resolve() for r in conf.trusted]
    try:
        if conf.launch:
            file,flags=launch_args(args)
        else:
            if not args: raise ValueError('missing source')
            file,flags=args[0],args[1:]
        if not in_scope(file,roots): raise ValueError('source outside checker roots')
        rc=run(pathlib.Path(file),flags,roots,trusted)
        return subprocess.call(args) if conf.launch and rc==0 else rc
    except Exception as e:
        print(f'limited-cpp: gate failure: {e}',file=sys.stderr); return 2
if __name__=='__main__': sys.exit(main())
