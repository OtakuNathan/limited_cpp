"""Each negative must be valid C++ without the plugin and fail for the expected rule."""
import pathlib
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

root = pathlib.Path(__file__).resolve().parents[1]
compiler, plugin = sys.argv[1:]
old = root / 'limited-cpp-v0.1/tests'
legacy = dict(good=None, ref='001', alias='001', deduced='001', capture='003',
              mutex='002', shared='002', move='004', cv='002', atomic='002',
              **{'return':'001', 'template':'001'})
cases = [
('escape','006','int f(int x){auto p=&lcpp::move<int>;p(x);return x;}'),
('poison','004','struct A{ A(const A&&)noexcept{} };'),
('copy_const_rvalue','004','struct A{A(const A&) noexcept;}; const A&& get(); void f(){auto a=get();}'),
('member','101','struct A{int n;};int f(A x){auto y=lcpp::move(x);return x.n;}'),
('indirect','104','void f(int*p){lcpp::move(p[2]);}'),
('pack',None,'template<class...T>void bar(T...xs){} template<class...T>void go(T...xs){bar(lcpp::move(xs)...);} void f(){go(1,2);}'),
('template_move','101','template<class T>T f(T x){lcpp::move(x);return x;} int g(){return f(3);}'),
('custom',None,'struct A {int*p; A(A&& x) noexcept:p(x.p){x.p=nullptr;} };'),
('shared_alias','002','#include <memory>\ntemplate<class T>using S=std::shared_ptr<T>; S<int> s;'),
('generic_lambda','101','auto f=[](auto x){lcpp::move(x);return x;};int g(){return f(3);}'),
('signature','001','using Bad=int& (*)();'),
('alias_template','002','#include <memory>\ntemplate<class T>using S=std::shared_ptr<T>;'),
('discarded','002','#include <mutex>\nvoid f(){std::mutex{};}'),
('after_sizeof',None,'int f(int x){auto y=lcpp::move(x);return sizeof(x);}'),
('consume_capture','104','int f(int x){auto cb=[n=x]()mutable{return lcpp::move(n);};return cb();}'),
('global','104','int x; auto y=lcpp::move(x);'),
('ignored_global',None,'int x; auto y=sizeof(lcpp::move(x));'),
('member_copy','007','struct A{A(const A&) noexcept;};struct B{A a; B(B&& x) noexcept:a(x.a){} };'),
('ctor_placement',None,'#include <new>\nstruct A{int* p; A(A&& x) noexcept:p(x.p){::new(p) int(42);} };'),
('user_move',None,'int move(int x){return x;} int f(int x){move(x);return x;}'),
('algorithm',None,'#include <algorithm>\nvoid f(int* x,int*y){std::move(x,x+1,y);}'),
('pointer',None,'int f(int x){auto cb=[p=&x]{return *p;};return cb();}'),
('lambda_ret','001','auto f=[]()->int& {static int x; return x;};'),
('extra','001','struct A { A(const A&,const int& x=0){} };'),
('generic','001','template<class T> void f(T x){} void g(int x){f<int&>(x);}'),
('macro','001','#define BAD(T) T&\nvoid g(BAD(int) x);'),
('delete',None,'struct A { A(A&&)=delete; A(const A&&)=delete; A& operator=(const A&)=delete; };'),
('computed',None,'template<bool B>struct A {A(A&&) noexcept(B){} }; A<true>* a;'),
('computed_bad','004','template<bool B>struct A {A(A&&) noexcept(B){} }; void f(A<false> a){A<false> b(static_cast<A<false>&&>(a));}'),
('fallback','004','struct A {A(const A&) noexcept;};void f(A x){auto y=lcpp::move(x);}'),
('new','007','struct A {int*p; A(A&&) noexcept:p(new int){} };'),
('dtor','007','struct A {~A() noexcept(false){} };'),
('assign','005','struct A{int x;}; void f(A x,A y){x=y;}'),
('stdmove','006','#include <utility>\nint f(int x){return std::move(x);}'),
('forward','006','#include <utility>\nint f(int x){return std::forward<int>(x);}'),
('builtin',None,'void f(int x,int*p){x=2;p=&x;}'),
('weak','002','#include <memory>\nusing P=std::weak_ptr<int>;'),
('nested','002','#include <memory>\n#include <vector>\nusing V=std::vector<std::shared_ptr<int>>;'),
('after','101','int f(int x){auto y=lcpp::move(x); return x;}'),
('again','101','int f(int x){lcpp::move(x);return lcpp::move(x);}'),
('pointer_move','101','int f(int*p){auto q=lcpp::move(p);return *p;}'),
('reassign','103','void f(int x){lcpp::move(x); x=4;}'),
('address','101','void f(int x){lcpp::move(x);auto p=&x;}'),
('branch','102','int f(int x,bool b){if(b)lcpp::move(x);return x;}'),
('all_paths','101','int f(int x,bool b){if(b)lcpp::move(x);else lcpp::move(x);return x;}'),
('loop','102','void f(int x,int n){while(n--)lcpp::move(x);}'),
('fresh',None,'void f(int n){while(n--){int x=n; lcpp::move(x);}}'),
('short','102','int f(int x,bool b){if(b && lcpp::move(x)){}return x;}'),
('early',None,'int f(int x,bool b){if(b)return lcpp::move(x);return x;}'),
('shadow',None,'int f(int x){{int x=2;lcpp::move(x);}return x;}'),
('uneval',None,'int f(int x){return sizeof(lcpp::move(x))+x;}'),
('capture','101','int f(int x){auto g=[y=lcpp::move(x)]{return y;};return x;}'),
('after_capture','101','void f(int x){lcpp::move(x);auto g=[x]{return x;};}'),
('lambda_local','101','auto g=[](int x){lcpp::move(x);return x;};'),
('field','104','struct S{int x;};void f(S s){lcpp::move(s.x);}'),
('pointee','104','void f(int*p){lcpp::move(*p);}'),
('conflict','105','void g(int,int); void f(int x){g(x,lcpp::move(x));}'),
('try','106','void f(int x){try{lcpp::move(x);}catch(...){}}'),
('downgrade','101','#include <lease.hpp>\nvoid f(int n){auto w=lease::access::make_rw(n);auto r=w.downgrade();(void)bool(w);}'),
('enable_shared','101','#include <lease.hpp>\nvoid f(int n){auto w=lease::access::make_rw(n);auto s=lease::access::enable_shared(w);(void)bool(w);}'),
]
def check(case):
    file, code, std, run = case
    flags = [compiler, f'-std=c++{std}', '-I'+str(root/'include'),
             '-I'+str(root.parent/'lease/lease'), '-I'+str(root.parent/'flux_foundry'), str(file)]
    if file.name=='lease_ff.cpp':
        flags += ['-pthread','-fno-exceptions','-DFLUX_FOUNDRY_NO_EXCEPTION_STRICT=1']
    if code:
        subprocess.run(flags+['-fsyntax-only'],check=True)
    flags += ['-fplugin='+plugin, '-fplugin-arg-lcpp-sdk='+str(root/'include'),
              '-fplugin-arg-lcpp-roots='+str(file.parent)]
    out = tmp / (file.stem+str(std))
    r = subprocess.run(flags+(['-o',str(out)] if run else ['-fsyntax-only']),
                       text=True, capture_output=True)
    if (r.returncode != (1 if code else 0) or
        (code and f'error: [LCPP{code}]' not in r.stderr) or
        (code in ('101','102','103') and 'note: binding consumed here' not in r.stderr)):
        return f'{file.name} C++{std} expected {code}: {r.stderr[:1400]}'
    if run:
        subprocess.run([out],check=True,timeout=15)

with tempfile.TemporaryDirectory() as folder:
    tmp = pathlib.Path(folder)
    jobs = [(old/((('bad_' if code else '')+name)+'.cpp'),code,14,not code)
            for name,code in legacy.items()]
    for name,code,source in cases:
        file = tmp/(name+'.cpp')
        file.write_text('#include <limited_cpp/move.hpp>\n'+source+'\n')
        jobs += [(file,code,s,False) for s in (14,20)]
    structured = tmp/'binding.cpp'
    structured.write_text('struct A {int n;}; int f(A a){auto& [x]=a;return x;}')
    jobs.append((structured,'001',20,False))
    jobs += [(root/'examples/lease_ff.cpp',None,s,True) for s in (14,20)]
    with ThreadPoolExecutor(4) as pool:
        errors = list(filter(None,pool.map(check,jobs)))
    print(f'{len(jobs)-len(errors)}/{len(jobs)} checks passed')
    if errors:
        sys.exit('\n'.join(errors))

# Exercise the actual object-producing command and the trust boundary.
with tempfile.TemporaryDirectory() as folder:
    base = pathlib.Path(folder)
    lib = base / 'library'
    lib.mkdir()
    (lib/'trusted.hpp').write_text('inline void read(int& x){}\n#define BUSINESS(T) T&\n')
    file = base/'main.cpp'
    obj = base/'main.o'
    flags = [compiler,'-std=c++14','-Xclang','-add-plugin','-Xclang','lcpp',
             '-c',str(file),'-o',str(obj)]
    sdk = '-fplugin-arg-lcpp-sdk='+str(root/'include')
    roots = '-fplugin-arg-lcpp-roots='+str(base)
    trusted = '-fplugin-arg-lcpp-trusted='+str(lib)
    load = '-fplugin='+plugin

    def gate(args, expected):
        obj.unlink(missing_ok=True)
        result = subprocess.run(flags+args, text=True, capture_output=True)
        if expected:
            if result.returncode!=1 or obj.exists() or expected not in result.stderr:
                sys.exit('gate failure '+str(args)+result.stderr)
        elif result.returncode or not obj.is_file():
            sys.exit('gate rejected valid source '+result.stderr)

    file.write_text('#include "library/trusted.hpp"\nint main(){int n=0;read(n);}')
    gate([], 'unable to find plugin')
    gate([load], 'LCPP000')
    gate([load,sdk,roots], 'LCPP001')
    gate([load,sdk,roots,trusted], None)
    gate([load,sdk,roots,'-fplugin-arg-lcpp-trusted='+str(base)], 'LCPP000')
    file.write_text('#include "library/trusted.hpp"\nvoid f(BUSINESS(int) x);')
    gate([load,sdk,roots,trusted], 'LCPP001')
    print('6/6 compile gate checks passed')
