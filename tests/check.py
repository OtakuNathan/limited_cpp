"""Each negative must be valid C++ without the plugin and fail for the expected rule."""
import pathlib
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

root = pathlib.Path(__file__).resolve().parents[1]
compiler, plugin = sys.argv[1:]
# The original C++14 cases run without SDK headers in their source. Keep
# them available independently of the retired v0.1 launcher.
legacy = [
    ('good.cpp', None, '''struct ReadLease { int token; };
struct Value {
  Value() = default;
  Value(const Value&) = delete;
  Value(Value&&) noexcept {}
};
int get(ReadLease v) { return v.token; }
int main() { auto f = [x=1]() {return x;}; return get({f()})!=1; }'''),
    ('bad_ref.cpp', '001', 'void f(int& x) { ++x; }\nint main(){int i=0;f(i);}'),
    ('bad_alias.cpp', '001', 'using Ref = int&;\nvoid f(Ref x) { ++x; }\nint main(){int i=0;f(i);}'),
    ('bad_deduced.cpp', '001', 'int main(){int i=0; auto& a=i; return a;}'),
    ('bad_capture.cpp', '003', 'int main(){int i=0;auto f=[&]{return i;};return f();}'),
    ('bad_mutex.cpp', '002', '#include <mutex>\nusing M = std::mutex;\nint main(){M m; m.lock();m.unlock();}'),
    ('bad_shared.cpp', '002', '#include <memory>\nint main(){auto x=std::make_shared<int>(1);return *x;}'),
    ('bad_move.cpp', '004', 'struct X { X()=default; X(X&&) {} }; int main(){X x; X y(static_cast<X&&>(x));}'),
    ('bad_cv.cpp', '002', '#include <condition_variable>\nint main(){ std::condition_variable cv; cv.notify_one(); }'),
    ('bad_atomic.cpp', '002', '#include <atomic>\nint main(){ std::atomic<int> a(1); return a.load(); }'),
    ('bad_return.cpp', '001', 'int i=1; decltype(auto) f(){return (i);} int main(){return f();}'),
    ('bad_template.cpp', '001', 'template<class T> using Ref=T&; void f(Ref<int> v){++v;} int main(){int x=0;f(x);}'),
]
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
('uneval',None,'int f(int x){(void)sizeof(lcpp::move(x));return x;}'),
('capture','101','int f(int x){auto g=[y=lcpp::move(x)]{return y;};return x;}'),
('after_capture','101','void f(int x){lcpp::move(x);auto g=[x]{return x;};}'),
('lambda_local','101','auto g=[](int x){lcpp::move(x);return x;};'),
('field','104','struct S{int x;};void f(S s){lcpp::move(s.x);}'),
('pointee','104','void f(int*p){lcpp::move(*p);}'),
('conflict','105','void g(int,int); void f(int x){g(x,lcpp::move(x));}'),
('try','106','void f(int x){try{lcpp::move(x);}catch(...){}}'),
('downgrade','101','#include <lease.hpp>\nvoid f(int n){auto w=lease::access::make_rw(n);auto r=w.downgrade();(void)bool(w);}'),
('enable_shared','101','#include <lease.hpp>\nvoid f(int n){auto w=lease::access::make_rw(n);auto s=lease::access::enable_shared(w);(void)bool(w);}'),
('escape_ret_ptr','107','int* f(){int x=1;return &x;}'),
('escape_ret_lambda','107','auto f(){int x=1;return [p=&x]{return *p;};}'),
('escape_ret_lease','107','#include <lease.hpp>\nauto f(){int x=1;return lease::access::make_rw(x);}'),
('escape_ret_borrow','107','#include <lease.hpp>\nauto f(){int x=1;auto rw=lease::access::make_rw(x);return rw.borrow_ro();}'),
('escape_outer_scope','107','void f(){int* p=nullptr;{int x=1;p=&x;}(void)p;}'),
('escape_outer_box','107','#include <lease.hpp>\n#include <memory/inplace_t.h>\nvoid f(){flux_foundry::inplace_t<lease::access::exclusive_access<int>> box;{int x=1;box.emplace(lease::access::make_rw(x));}}'),
('escape_global','107','int* g=nullptr; void f(){int x=1;g=&x;}'),
('escape_member','107','struct S{int* p=nullptr; void f(){int x=1;p=&x;}};'),
('escape_out_param','107','void f(int** out){int x=1;*out=&x;}'),
('escape_ret_vec','107','#include <vector>\nstd::vector<int*> f(){int x=1;std::vector<int*> v;v.push_back(&x);return v;}'),
('escape_ret_cstr','107','#include <string>\nconst char* f(){std::string s="hi";return s.c_str();}'),
('escape_ret_array','107','int* f(){int a[2]={1,2};return a;}'),
('escape_annotated','107','[[clang::annotate("lcpp.escape")]] void sink(int*); void f(){int x=1;sink(&x);}'),
('escape_ff_via_after','107','#include <flow/flow.h>\nstruct Ex{void dispatch(flux_foundry::task_wrapper_sbo t) noexcept{t();}}; void f(Ex* ex){int n=0; auto bp=flux_foundry::make_blueprint<int,flux_foundry::flow_async_agg_err_t>()|flux_foundry::transform([p=&n](int x) noexcept{*p=x;return x;})|flux_foundry::via(ex)|flux_foundry::end(); (void)bp;}'),
('escape_ff_via_before','107','#include <flow/flow.h>\nstruct Ex{void dispatch(flux_foundry::task_wrapper_sbo t) noexcept{t();}}; void f(Ex* ex){int n=0; auto bp=flux_foundry::make_blueprint<int,flux_foundry::flow_async_agg_err_t>()|flux_foundry::via(ex)|flux_foundry::transform([p=&n](int x) noexcept{*p=x;return x;})|flux_foundry::end(); (void)bp;}'),
('alias_after_move','101','int f(int x){int* p=&x; auto y=lcpp::move(x); (void)y; return *p;}'),
('alias_lambda_after_move','101','int f(int x){auto cb=[p=&x]{return *p;}; auto y=lcpp::move(x); (void)y; return cb();}'),
('alias_lease_after_move','101','#include <lease.hpp>\nint f(int x){auto rw=lease::access::make_rw(x); auto y=lcpp::move(x); (void)y; return lease::access::value(rw);}'),
('alias_branch_move','102','int f(int x,bool b){int* p=&x; if(b) lcpp::move(x); return *p;}'),
('alias_repointed_ok',None,'int f(int x){int* p=&x; int y=2; auto z=lcpp::move(x); (void)z; p=&y; return *p;}'),
('local_ptr_sync_ok',None,'int f(int x){int* p=&x; return *p;}'),
('member_addr_ok',None,'struct S{int n=1; int* ptr(){return &n;}};'),
('lease_extract_addr','108','#include <lease.hpp>\nstruct D{int n;}; void f(D d){auto rw=lease::access::make_rw(d); int* p=&lease::access::access(rw)->n; (void)p;}'),
('lease_extract_ro_addr','108','#include <lease.hpp>\nstruct D{int n;}; void f(D d){auto ro=lease::access::make_ro(d); const int* p=&ro->n; (void)p;}'),
('lease_extract_arrow','108','#include <lease.hpp>\nstruct D{int n;}; void f(D d){auto ro=lease::access::make_ro(d); auto p=ro.operator->(); (void)p;}'),
('lease_store_write_arrow','108','#include <lease.hpp>\nstruct D{int n;}; void f(D d){auto rw=lease::access::make_rw(d); auto g=rw.operator->(); (void)g;}'),
('scalar_arrow',None,'struct D{int n;}; int f(D d){auto p=&d; return p->n;}'),
('scalar_lease',None,'#include <lease.hpp>\nstruct D{int n;}; int f(D d){auto ro=lease::access::make_ro(d);return ro->n;}'),
('scalar_snapshot',None,'struct D{int n;}; int f(D d){auto p=&d;int y=p->n;lcpp::move(d);return y;}'),
('escape_arrow','107','struct D{int n;}; int* f(D d){auto p=&d;return &p->n;}'),
('escape_static','107','int* f(int n){static int* p=&n;return p;}'),
('escape_thread','107','void f(int n){thread_local int* p=&n;}'),
('static_raw','013','int* f(){static int n;static int* p=&n;return p;}'),
('escape_addressof','107','#include <memory>\nint* g; void f(int n){g=std::addressof(n);}'),
('escape_builtin','107','int* g; void f(int n){g=__builtin_addressof(n);}'),
('lease_addressof','108','#include <memory>\n#include <lease.hpp>\nstruct D{int n;}; const int* f(lease::access::shared_access<D> ro){return std::addressof(ro->n);}'),
('lease_array_decay','108','#include <lease.hpp>\nstruct D{int a[2];}; const int* f(lease::access::shared_access<D> ro){return ro->a;}'),
('lease_array_read',None,'#include <lease.hpp>\nstruct D{int a[2];}; int f(lease::access::shared_access<D> ro){return ro->a[1];}'),
('indirect_copy','101','int f(int x){auto p=&x;auto q=&p;auto r=*q;lcpp::move(x);return *r;}'),
('indirect_direct','101','int f(int x){auto p=&x;auto q=&p;lcpp::move(x);return **q;}'),
('indirect_three','101','int f(int x){auto p=&x;auto q=&p;auto t=&q;auto r=**t;lcpp::move(x);return *r;}'),
('indirect_snapshot',None,'int f(int x,int y){auto p=&x;auto q=&p;auto r=*q;p=&y;lcpp::move(y);return *r;}'),
('indirect_move_ptr',None,'int f(int x){auto p=&x;auto q=&p;auto r=*q;lcpp::move(p);return *r;}'),
('indirect_repoint',None,'int f(int x,int y){auto p=&x;auto q=&p;p=&y;lcpp::move(x);return **q;}'),
('indirect_branch','102','int f(int x,bool b){auto p=&x;auto q=&p;auto r=*q;if(b)lcpp::move(x);return *r;}'),
('indirect_address','107','int* f(int x){auto p=&x;return &*p;}'),
('indirect_store',None,'int f(int x,int y){auto p=&x;auto q=&p;*q=&y;lcpp::move(x);return **q;}'),
('indirect_store_use','101','int f(int x,int y){auto p=&x;auto q=&p;*q=&y;lcpp::move(y);return *p;}'),
('indirect_store_escape','107','void f(int** out,bool b){int x;int* p=nullptr;auto q=&p;if(b)q=out;*q=&x;}'),
('indirect_store_scope','107','void f(){int* p=nullptr;auto q=&p;{int x;*q=&x;}}'),
('alias_branch_target','102','int f(int x,int y,bool b){auto p=&x;if(b)p=&y;lcpp::move(x);return *p;}'),
('indirect_branch_target','102','int f(int x,int y,bool b){auto p=&x;auto t=&y;auto q=b?&p:&t;lcpp::move(x);return **q;}'),
('escape_const_array','107','const int* f(){int a[2];return a;}'),
('indirect_index','101','int f(int x){auto p=&x;auto q=&p;auto r=q[0];lcpp::move(x);return *r;}'),
('pointer_array_read','101','int f(int x){int* a[]={&x};auto r=a[0];lcpp::move(x);return *r;}'),
('pointer_array_external',None,'int* f(int* x){int* a[]={x};return a[0];}'),
('pointer_array_mixed','102','int f(int x,int y,int i){int* a[]={&x,&y};auto r=a[i];lcpp::move(x);return *r;}'),
]

swap = '#include <limited_cpp/swap.hpp>\n'
vec = '#include <vector>\n'
lease = '#include <lease.hpp>\nnamespace la=lease::access;\n'
cases += [
('snapshot',None,lease+'struct D{int a;}; D f(D d){auto ro=la::make_ro(d);return la::value(ro);}'),
('snapshot_field',None,lease+'struct P{int a;}; struct D{P p;}; P f(D d){auto ro=la::make_ro(d);return ro->p;}'),
('snapshot_pointer','107',lease+'struct D{int* p;}; D f(int x){D d{&x};auto ro=la::make_ro(d);return la::value(ro);}'),
('ptr_passthrough',None,lease+'int* f(int* p){return la::access(p);}'),
('value_addr','107',lease+'int* f(int n){return la::access(n);}'),
('string_copy',None,'#include <string>\nstd::string f(){char a[]="hi";return std::string(a);}'),
('range_copy',None,vec+'std::vector<int> f(){int a[]={1,2};return std::vector<int>(a,a+2);}'),
('lease_data','108',lease+'#include <array>\nstruct D{std::array<int,2> a;};const int* f(la::shared_access<D> r){return r->a.data();}'),
('lease_item',None,lease+'#include <array>\nstruct D{std::array<int,2> a;};int f(la::shared_access<D> r){return r->a.at(0);}'),
('bad_swap','008',swap+'void f(int x,int y){std::swap(x,y);}'),
('swap_member','008',vec+'void f(std::vector<int> x,std::vector<int> y){x.swap(y);}'),
('swap_subobject','008',swap+'struct D{int n;};void f(D a,D b){lcpp::swap(a.n,b.n);}'),
('swap_fn','008',swap+'void f(){auto fn=&lcpp::swap<int>;}'),
('swap_const_field','008',swap+'struct A{const int x;};void f(A a,A b){lcpp::swap(a,b);}'),
('swap_copy','004',swap+'struct A{A(const A&) noexcept;};void f(A a,A b){lcpp::swap(a,b);}'),
('swap_scope','107',swap+'void f(int* p){{int x;auto q=&x;lcpp::swap(p,q);}}'),
('swap_alias','101',swap+'int f(int x,int y){auto p=&x;auto q=&y;lcpp::swap(p,q);lcpp::move(y);return *p;}'),
('swap_live',None,swap+'int f(int x,int y){auto p=&x;auto q=&y;lcpp::swap(p,q);lcpp::move(x);return *p;}'),
('swap_indirect','101',swap+'int f(int x,int y){auto p=&x;auto q=&y;auto a=&p;auto b=&q;lcpp::swap(a,b);lcpp::move(y);return **a;}'),
('swap_consumed','101',swap+'void f(int a,int b){lcpp::move(a);lcpp::swap(a,b);}'),
('swap_lease','101',swap+lease+'int f(int x,int y){auto a=la::make_rw(x);auto b=la::make_rw(y);lcpp::swap(a,b);lcpp::move(y);return la::value(a);}'),
('alias_conflict','105','void sink(int,int);void f(int x){auto p=&x;sink(*p,lcpp::move(x));}'),
('owner_reset','109',swap+'int f(std::unique_ptr<int> x){auto p=x.get();x.reset();return *p;}'),
('owner_return','107',swap+'int* f(std::unique_ptr<int> x){return x.get();}'),
('storage_swap','109',swap+vec+'int f(std::vector<int> a,std::vector<int> b){auto p=a.data();lcpp::swap(a,b);return *p;}'),
('storage_self',None,swap+vec+'int f(std::vector<int> a){auto p=a.data();lcpp::swap(a,a);return *p;}'),
('storage_branch','109',vec+'int f(std::vector<int> a,bool b){auto p=a.begin();if(b)a.clear();return *p;}'),
('storage_loop','109',vec+'int f(std::vector<int> a,int n){auto p=&a.at(0);while(n--)a.reserve(4);return *p;}'),
('storage_copied','109',vec+'int f(std::vector<int> a){auto p=&a.front();auto q=p;a.erase(a.begin());return *q;}'),
('storage_refresh',None,vec+'int f(std::vector<int> a){auto p=a.data();a.push_back(4);p=a.data();return *p;}'),
('insert_ok',None,vec+'std::vector<int> f(std::vector<int> a){a.insert(a.begin(),1);return a;}'),
('storage_field','109',vec+'struct X{int n;};int f(std::vector<X> a){auto p=&a[0].n;a.clear();return *p;}'),
('storage_iterator','109',vec+'int f(std::vector<int> a){auto p=a.insert(a.begin(),1);a.clear();return *p;}'),
('iterator_address','109',vec+'int f(std::vector<int> a){auto p=&*a.begin();a.clear();return *p;}'),
('storage_via_ptr','109',vec+'int f(std::vector<int> a){auto v=&a;auto p=(*v).data();v->clear();return *p;}'),
('storage_early',None,vec+'int f(std::vector<int> a){auto p=&a[0];int n=*p;a.clear();return n;}'),
('foreign_method',None,'struct D{int* get();void reset();};int f(D a){auto p=a.get();a.reset();return *p;}'),
('storage_string','109','#include <string>\nchar f(std::string a){auto p=a.c_str();a.append("x");return *p;}'),
('storage_deque','109','#include <deque>\nint f(std::deque<int> a){auto p=&a.back();a.push_front(1);return *p;}'),
]
cases += [
('implicit_id','009','struct Id{Id(int);};void query(Id);void f(){query(42);}'),
('implicit_default_arg','009','struct Id{Id(int,int=1);};'),
('implicit_template','009','template<class T> struct Id{Id(T);};'),
('implicit_op','009','struct Id{operator int() const;};int f(Id x){return x;}'),
('implicit_bool','009','struct Id{operator bool() const;};'),
('explicit_id',None,'struct Id{explicit Id(int);};Id::Id(int){} void query(Id);void f(){query(Id{42});}'),
('explicit_op',None,'struct Id{explicit operator int() const;};int f(Id x){return static_cast<int>(x);}'),
('explicit_bool',None,'struct Id{explicit operator bool() const;};bool f(Id x){if(x)return true;return false;}'),
('ordinary_ctors',None,'struct Id{Id();Id(int,int);Id(const Id&);Id(Id&&) noexcept;Id(double)=delete;};'),
('numeric_widen',None,'long long f(int x){return x;}'),
]
cases += [
('comma_decl','010','struct X{}; X operator,(X,X);'),
('and_decl','010','struct X{bool operator&&(X) const;};'),
('or_friend','010','struct X{friend bool operator||(X,X);};'),
('addr_member','010','struct X{X* operator&();};'),
('addr_free','010','struct X{}; int operator&(X);'),
('addr_template','010','template<class T> struct X{T* operator&();};'),
('binary_amp',None,'struct X{X operator&(int) const;}; X operator&(X,X);X f(X a,X b){return (a&b)&3;}'),
('builtin_ops',None,'struct X{explicit operator bool() const;};bool f(X x,int n){auto p=&x;return (void(n),p && (x || n>1));}'),
('keep_not',None,'struct X{bool operator!() const;}; bool f(X x){return !x;}'),
]
for label,expr in [('comma','(a,b)'),('and','a && b'),('or','a || b'),('addr','&a'),
                   ('named_member','a.operator&()'),('named_free','operator||(a,b)')]:
    cases.append(('external_'+label,'010','#include "trusted/operators.hpp"\nint f(X a,X b){return '+expr+';}'))
cases.append(('external_internal',None,'#include "trusted/operators.hpp"\nint f(X a){return internal(a);}'))
hints = dict(zip('001 002 003 004 005 006 007 008 101 102 103 104 105 106 107 108 109'.split(),
                 ['Pass an independent','single Owner','Capture an independent','genuine nonthrowing',
                  'new binding','give it up','fallible preparation','lcpp::swap','before transfer',
                  'live path','fresh binding','whole mutable','separate statement','synchronous',
                  'within its lifetime','pass the Lease','fresh borrow']))

hierarchy = 'struct B{int id;}; struct D:B{int extra;}; '
for label, code, body in [
    ('init','011','void f(D d){B b=d;}'),
    ('direct','011','void f(D d){B b(d);}'),
    ('cast','011','void f(D d){auto b=static_cast<B>(d);}'),
    ('move','011','void f(D d){B b=lcpp::move(d);}'),
    ('pass','011','void take(B); void f(D d){take(d);}'),
    ('return','011','B f(D d){return d;}'),
    ('generic','011','template<class T>B f(T x){return x;} B g(D d){return f(d);}'),
    ('deref','011','B f(D d){B* p=&d;return *p;}'),
    ('new','011','B* f(D d){return new B(d);}'),
    ('whole',None,'D f(D d){D copy=d;return copy;}'),
    ('poly',None,'int f(D d){const B* p=&d;return p->id;}'),
    ('project',None,'B f(D d){return B{d.id};}'),
    ('global','012','D a[2]; B* p=a;'),
    ('range_for','011','void f(){D a[2];for(B b:a){(void)b;}}'),
    ('decay','012','void f(){D a[3];B* p=a;}'),
    ('range_arg','012','void scan(const B*);void f(){D a[3];scan(a);}'),
    ('alias','012','void f(){D a[3];D* p=a;const B* q=p;}'),
    ('heap','012','void f(){B* p=new D[3];}'),
    ('param','012','void f(D a[]){B* p=a;}'),
    ('index','012','int f(D* d){B* p=d;return p[1].id;}'),
    ('increment','012','void f(){D a[3];B* p=&a[0];++p;}'),
    ('offset','012','void f(D* d){auto p=static_cast<B*>(d);auto q=p; q+=2;}'),
    ('diff','012','auto f(D* d,B* x){B* p=d;return x-p;}'),
    ('branch','012','int f(D* d,B* p,bool b){if(b)p=d;return p[1].id;}'),
    ('reset',None,'int f(D* d,B* x){B* p=d;p=x;return p[1].id;}'),
    ('per_element',None,'int f(D* d,int i){const B* p=&d[i];return p->id;}'),
    ('ordinary',None,'int f(){B a[2]{};B* p=a;return p[1].id;}'),
    ('ptr_array',None,'int f(D a,D b){B* p[]={&a,&b};return p[1]->id;}'),
    ('base_init',None,'struct E:B{E(const E& e):B(e){}};'),
]:
    cases.append(('inherit_'+label,code,hierarchy+body))
for label,code,body in [
    ('push_base','011','void f(D* d){B* p=d; std::vector<B> a;a.push_back(*p);}'),
    ('loop','011','void f(std::vector<D> a){for(B b:a){(void)b;}}'),
    ('push','011','void f(D d){std::vector<B> v;v.push_back(d);}'),
    ('emplace','011','void f(D d){std::vector<B> v;v.emplace_back(d);}'),
    ('range','011','void f(std::vector<D> d){std::vector<B> v(d.begin(),d.end());}'),
    ('data','012','void f(std::vector<D> d){B* p=d.data();}'),
    ('pointers',None,'void f(D* d){std::vector<B*> v;v.push_back(d);}'),
]:
    cases.append(('inherit_vec_'+label,code,vec+hierarchy+body))
cases += [
('poly_slice','011','struct Base{virtual int id()const;};struct Child:Base{int id()const override;};Base f(Child c){return c;}'),
('crtp',None,'template<class T> struct Base{};struct X:Base<X>{};X f(X x){return x;}'),
('unique_slice','011','#include <memory>\n'+hierarchy+'void f(D d){auto p=std::make_unique<B>(d);}'),
]
hints['011']='Keep the derived value'
cases += [
('immutable_static',None,'const int* f(){static const int n=1;return &n;}'),
('raw_global','013','int g;const int* f(){return &g;}'),
('raw_alias','013','int g;int* f(bool b,int* p){if(b)p=&g;return p;}'),
('raw_tls','013','thread_local int g;int* f(){return &g;}'),
('raw_tls_local','013','int* f(){static thread_local int g;auto p=&g;return p;}'),
('raw_field','013','struct D{int x;};D g;int* f(){return &g.x;}'),
('raw_array','013','int g[3];int* f(){return g;}'),
('raw_address','013','#include <memory>\nint g;int* f(){return std::addressof(g);}'),
('raw_snapshot','013','struct D{int* p;};int g;D f(){return D{&g};}'),
('raw_capture','013','int g;auto f(){return [p=&g]{return *p;};}'),
('raw_data','013',vec+'std::vector<int> g;int* f(){return g.data();}'),
('raw_output','013','int g;void f(int** p){*p=&g;}'),
('raw_access','013',lease+'int g;int* f(){return la::access(g);}'),
('raw_pointer','013','int g;int* const p=&g;int* f(){return p;}'),
('global_value',None,'struct D{int x;};D g;D f(){return g;}'),
('tls_value',None,'thread_local int g;int f(){auto p=&g;return *p;}'),
('global_rw',None,lease+'int g;auto f(){return la::make_rw(g);}'),
('static_ro',None,lease+'auto f(){static int g;auto h=la::make_ro(g);return h;}'),
('tls_rw',None,lease+'thread_local int g;auto f(){return la::make_rw(g);}'),
('tls_handoff','013',lease+'thread_local int g;[[clang::annotate("lcpp.escape")]] void send(la::shared_access<int>);void f(){auto h=la::make_ro(g);send(h);}'),
('global_handoff',None,lease+'int g;[[clang::annotate("lcpp.escape")]] void send(la::shared_access<int>);void f(){auto h=la::make_ro(g);send(h);}'),
('global_record_pointer','013','struct D{int* p;};D g;int* f(){return g.p;}'),
('global_record_copy','013','struct D{int* p;};D g;D f(){return g;}'),
('global_indirect','013','int* p;int* f(){auto q=&p;return *q;}'),
('global_pointer_clone','013',lease+'int* p;int* f(){auto h=la::make_ro(p);return la::value(h);}'),
('global_record_value','013',lease+'struct D{int* p;};D g;D f(){auto h=la::make_ro(g);return la::value(h);}'),
('global_record_clone','013',lease+'struct D{int* p;};D g;D f(){auto h=la::make_ro(g);return h.clone();}'),
('global_lease_snapshot',None,lease+'struct D{int n;};D g;D f(){auto h=la::make_ro(g);return la::value(h);}'),
('global_internal',None,'int g;void f(){auto p=&g;++*p;}'),
('tls_read',None,lease+'thread_local int g;int f(){auto h=la::make_ro(g);return la::value(h);}'),
]
hints['013']='Lease'
defer = '#include <limited_cpp/defer.hpp>\n'
sink = 'void use(int,int);'
cases += [
('order_arg_pointer','105',sink+'void f(int* p){use(*p,++*p);}'),
('order_pointer_slot',None,'void use(int*,int);void f(int* p){use(p,++*p);}'),
('order_fields',None,sink+'struct D{int x,y;};void f(D d){use(d.x,++d.y);}'),
('order_field','105',sink+'struct D{int x,y;};void f(D d){use(d.x,++d.x);}'),
('order_arrow','105',sink+'struct D{int x,y;};void f(D* d){use(d->x,++d->x);}'),
('order_read_after_write','105',sink+'void f(int x){auto p=&x;use(++x,*p);}'),
('order_alias','105',sink+'void f(int x){auto p=&x;use(*p,++x);}'),
('order_write_alias','105',sink+'void f(int x){auto p=&x;use(x,(*p=5));}'),
('order_two_writes','105',sink+'void f(int x){auto p=&x;use(++*p,x++);}'),
('order_swap','105',swap+sink+'void f(int x,int y){use(x,(lcpp::swap(x,y),0));}'),
('order_clear','105',vec+sink+'void f(std::vector<int> v){auto p=v.data();use(*p,(v.clear(),0));}'),
('order_borrow','105',vec+'void use(int*,int);void f(std::vector<int> v){use(v.data(),(v.clear(),0));}'),
('order_ctor','105','struct D{D(int,int);};void f(int x){auto p=&x;D d(*p,++x);}'),
('order_braces',None,'struct D{D(int,int);};void f(int x){auto p=&x;D d{*p,++x};}'),
('order_reads',None,sink+'void f(int x){auto p=&x;use(*p,x);}'),
('order_independent',None,sink+'void f(int x,int y){auto p=&x;use(*p,++y);}'),
('order_pointer_value',None,'void use(int*,int);void f(int x){auto p=&x;use(p,++x);}'),
('order_sequence',None,'int f(int x){return (++x, x && ++x ? x++ : ++x);}'),
('order_simple_assign',None,'int f(int x){x=x+1;return x;}'),
('order_unevaluated',None,'int f(int x){return int(sizeof(++x))+x;}'),
]
cases += [
('defer_dead','101',defer+'void f(){auto g=lcpp::defer([]() noexcept {});auto h=lcpp::move(g);g.cancel();}'),
('defer_cancel_escape','107',defer+'auto f(int x){auto g=lcpp::defer([p=&x]() noexcept {++*p;});g.cancel();return g;}'),
('defer_cancel_branch','101',defer+'void f(int x,bool b){auto g=lcpp::defer([p=&x]() noexcept {++*p;});if(b)g.cancel();lcpp::move(x);}'),
('defer_escape','107',defer+'auto f(int x){return lcpp::defer([p=&x]() noexcept {++*p;});}'),
('defer_scope','101',defer+'void f(int x){auto g=lcpp::defer([p=&x]() noexcept {++*p;});lcpp::move(x);}'),
('defer_branch','102',defer+'void f(int x,bool b){LCPP_DEFER([p=&x]() noexcept {++*p;});if(b)lcpp::move(x);}'),
('defer_storage','109',defer+vec+'void f(std::vector<int> v){LCPP_DEFER([p=v.data()]() noexcept {++*p;});v.clear();}'),
('defer_cancel',None,defer+'void f(int x){auto g=lcpp::defer([p=&x]() noexcept {++*p;});g.cancel();lcpp::move(x);}'),
('defer_move_cancel',None,defer+'void f(int x){auto g=lcpp::defer([p=&x]() noexcept {++*p;});auto h=lcpp::move(g);h.cancel();lcpp::move(x);}'),
('defer_move_scope','101',defer+'void f(int x){auto g=lcpp::defer([p=&x]() noexcept {++*p;});auto h=lcpp::move(g);lcpp::move(x);}'),
('defer_copy','004',defer+'struct C{C(const C&) noexcept;void operator()() noexcept;};void f(C c){auto g=lcpp::defer(c);}'),
]
hints['012']='Iterate with the derived'
hints['010'] = 'overloaded'
hints['009'] = 'Declare the conversion explicit'

storage = '#include <limited_cpp/storage.hpp>\n#include <memory>\n'
block = storage+'struct D{int x;};void f(bool b){std::allocator<D> a;auto p=lcpp::allocate(&a,1);'
live = block+'auto q=lcpp::construct_at(p);'
release = 'lcpp::deallocate(&a,p,1);'
cases += [
    ('allocator_direction',None,storage+"""
struct Source { int domain; };
struct Dest {
    int domain;
    constexpr bool can_deallocate_from(Source s) const noexcept { return domain == s.domain; }
};
static_assert(lcpp::can_query_compatibility<Dest,Source>::value, "destination can answer");
static_assert(!lcpp::can_query_compatibility<Source,Dest>::value, "no reverse lookup");
static_assert(noexcept(lcpp::can_deallocate_from(Dest{1},Source{1})), "nonthrowing");
static_assert(lcpp::can_deallocate_from(Dest{1},Source{1}), "compatible");
static_assert(!lcpp::can_deallocate_from(Dest{1},Source{2}), "incompatible");
"""),
    ('allocator_probe',None,storage+"""
struct Empty {};
struct Mutable { bool can_deallocate_from(Empty) noexcept; };
struct Wrong { int can_deallocate_from(Empty) const noexcept; };
struct Throws { bool can_deallocate_from(Empty) const; };
struct Copy { Copy(const Copy&) noexcept(false); };
struct TakesCopy { bool can_deallocate_from(Copy) const noexcept; };
static_assert(!lcpp::can_query_compatibility<Empty,Empty>::value, "no implicit compatibility");
static_assert(!lcpp::can_query_compatibility<Mutable,Empty>::value, "const required");
static_assert(!lcpp::can_query_compatibility<Wrong,Empty>::value, "exact bool required");
static_assert(!lcpp::can_query_compatibility<Throws,Empty>::value, "noexcept required");
static_assert(!lcpp::can_query_compatibility<TakesCopy,Copy>::value, "source copy can throw");
"""),
]
hints['014']='Owner'
hints['015']='raw storage'
cases += [
('life_lease_ro','108',lease+'struct D{};void f(la::shared_access<D> r){r->~D();}'),
('life_lease_rw','108',lease+'struct D{};void f(la::exclusive_access<D> w){w->~D();}'),
('life_explicit','014','struct D{};void f(D d){d.~D();}'),
('life_new','014','int* f(){return new int(1);}'),
('life_placement','014','#include <new>\nvoid f(int* p){::new(p) int(1);}'),
('life_free','014','#include <cstdlib>\nvoid f(void* p){std::free(p);}'),
('life_raw','014',storage+'void f(std::allocator<int>* a,int* p){lcpp::deallocate(a,p,1);}'),
('life_indirect','014',storage+'void f(){auto fn=&lcpp::destroy_at<int>;}'),
('life_only_destroy','014',storage+'void f(int* p){lcpp::destroy_at(p);}'),
('life_only_delete','014','void f(int* p){delete p;}'),
('life_only_return',None,storage+'void f(std::allocator<int>* a,int* p){lcpp::deallocate(a,p,1);}'),
('life_checked','101','int f(int x){lcpp::move(x);return x;}'),
('life_borrow','015',storage+'void f(std::unique_ptr<int> p){delete p.get();}'),
('life_borrow_alias','015',storage+'void f(std::unique_ptr<int> p){auto q=p.get();delete q;}'),
('life_local_destroy','015',storage+'struct D{};void f(D d){lcpp::destroy_at(&d);}'),
('life_wrong_release','015',live+'delete q;}'),
('life_local_deallocate','014',storage+'void f(std::allocator<int>* a,int* p){a->deallocate(p,1);}'),
('life_stack','015','void f(int x){auto p=&x;delete p;}'),
('life_deleted','015','void f(){auto p=new int(1);delete p;*p=1;}'),
('life_live','015',live+release+'}'),
('life_branch','015',live+'if(b)lcpp::destroy_at(q);'+release+'}'),
('life_double','015',block+release+release+'}'),
('life_twice','015',live+'lcpp::destroy_at(q);lcpp::destroy_at(p);}'),
('life_late','015',live+'lcpp::destroy_at(q);p->x=1;}'),
('life_overwrite','015',live+'lcpp::construct_at(p);}'),
('life_reuse',None,live+'lcpp::destroy_at(q);auto r=lcpp::construct_at(p);lcpp::destroy_at(r);'+release+'}'),
]

many = block.replace('&a,1','&a,4')
give_back = 'lcpp::deallocate(&a,p,4);}'
owned = storage+'struct D{int x;};void f(unsigned i){auto a=std::make_unique<D[]>(4u);'
cases += [
('life_off_zero','015',block+'lcpp::construct_at(p+0);'+release+'}'),
('life_off_element','015',many+'lcpp::construct_at(2+p);'+give_back),
('life_off_alias',None,many+'auto q=p+2;lcpp::construct_at(q);q->x=1;lcpp::destroy_at(&p[2]);'+give_back),
('life_off_mixed','015',many+'lcpp::construct_at(p+2);p[1].x=1;}'),
('life_off_plus','015',many+'auto q=p;q+=1;lcpp::deallocate(&a,q,4);}'),
('life_off_minus',None,many+'auto q=p+2;lcpp::deallocate(&a,q-2,4);}'),
('life_off_advance','015',many+'++p;'+give_back),
('life_off_after','015',many+give_back[:-1]+'p[0].x=1;}'),
('life_off_unknown','015',many+'auto q=p+b;'+give_back[:-1]+'q->x=1;}'),
('life_off_bound','015',many+'lcpp::construct_at(p+4);}'),
('life_off_negative','015',many+'lcpp::construct_at(p-1);}'),
('life_off_count','015',many+release+'}'),
('life_off_place',None,many+'auto q=::new(p+2) D{};lcpp::destroy_at(q);'+give_back),
('life_off_place_live','015',many+'::new(p+2) D{};'+give_back),
('life_allocator_release','015',live+'a.deallocate(p,1);}'),
('life_off_join','015',many+'auto q=lcpp::allocate(&a,4);lcpp::construct_at(p);auto r=b?p:q;lcpp::deallocate(&a,r,4);}'),
('life_off_new','015','void f(){auto p=new int[4];delete[] (p+1);}'),
('life_off_new_kind','015','void f(){auto p=new int[4];delete p;}'),
('life_arr_dynamic',None,owned+'auto q=a.get()+i;lcpp::destroy_at(q);lcpp::construct_at(q);}'),
('life_arr_rebuild',None,owned+'auto q=a.get()+1;lcpp::destroy_at(q);lcpp::construct_at(q);a[1].x=1;}'),
('life_arr_borrow','015',owned+'delete[] a.get();}'),
('life_arr_release','015',owned+'auto q=a.release();delete[] (q+1);}'),
('life_arr_released_bounds','015',owned+'auto p=a.release();p[4].x=1;}'),
('life_arr_changed',None,owned+'a.reset(new D[8]);a[5].x=1;}'),
('life_off_address','015',many+'lcpp::construct_at(std::addressof(p[2]));'+give_back),
('life_arr_bounds','015',owned+'a[4].x=1;}'),
('life_arr_dead','015',owned+'lcpp::destroy_at(a.get()+1);a[1].x=1;}'),
('life_arr_other',None,owned+'lcpp::destroy_at(a.get()+1);a[2].x=1;lcpp::construct_at(a.get()+1);}'),
]
deferred = defer+live
cases += [
('life_arr_unrestored','015',owned+'lcpp::destroy_at(a.get()+2);}'),
('life_arr_reset','015',owned+'lcpp::destroy_at(a.get()+2);a.reset();}'),
('life_deferred_access','015',deferred+'LCPP_DEFER([q]() noexcept {q->x=1;});lcpp::destroy_at(q);'+release+'}'),
('life_deferred_cancel',None,deferred+'auto g=lcpp::defer([q]() noexcept {q->x=1;});g.cancel();lcpp::destroy_at(q);'+release+'}'),
('life_deferred_move','015',deferred+'auto g=lcpp::defer([q]() noexcept {q->x=1;});auto h=lcpp::move(g);lcpp::destroy_at(q);}'),
('life_deferred_init','015',deferred+'LCPP_DEFER([r=q]() noexcept {r->x=1;});q=nullptr;lcpp::destroy_at(p);}'),
('life_deferred_lifo',None,deferred+'LCPP_DEFER([pool=&a,p]() noexcept {lcpp::deallocate(pool,p,1);});LCPP_DEFER([q]() noexcept {lcpp::destroy_at(q);});}'),
('life_deferred_order','015',deferred+'LCPP_DEFER([q]() noexcept {lcpp::destroy_at(q);});LCPP_DEFER([pool=&a,p]() noexcept {lcpp::deallocate(pool,p,1);});}'),
]
hints['016']='borrow cannot become an Owner'
cases += [
('cleanup_explicit','014',storage+'void f(int* p){std::default_delete<int>{}(p);}'),
('cleanup_array','014',storage+'void f(int* p){std::default_delete<int[]>{}(p);}'),
('cleanup_named','014',storage+'void f(std::default_delete<int> d,int* p){d(p);}'),
('cleanup_member','014',storage+'void f(std::unique_ptr<int> p){p.get_deleter()(p.get());}'),
('cleanup_free','014','#include <cstdlib>\nvoid f(void* p){std::free(p);}'),
('cleanup_operator','014','#include <new>\nvoid f(void* p){::operator delete(p);}'),
('cleanup_allocator','014',storage+'void f(std::allocator<int>* a,int* p){a->deallocate(p,1);}'),
('cleanup_traits','014',storage+'void f(std::allocator<int> a,int* p){std::allocator_traits<std::allocator<int>>::destroy(a,p);}'),
('cleanup_native','014','void f(int* p){delete p;}'),
('cleanup_raii',None,storage+'void f(){auto x=std::make_unique<int[]>(4u);auto y=lcpp::move(x);y.reset();}'),
('cleanup_foreign',None,'struct D{void destroy_at(int*);};void f(D d,int* p){d.destroy_at(p);}'),
('adopt_direct','016',storage+'void f(std::unique_ptr<int> x){std::unique_ptr<int> y(x.get());}'),
('adopt_alias','016',storage+'void f(std::unique_ptr<int> x){auto p=x.get();std::unique_ptr<int> y(p);}'),
('adopt_branch','016',storage+'void f(bool b,int* p,std::unique_ptr<int> x){if(b)p=x.get();std::unique_ptr<int> y(p);}'),
('adopt_reset','016',storage+'void f(std::unique_ptr<int> x){x.reset(x.get());}'),
('adopt_reset_alias','016',storage+'void f(std::unique_ptr<int> x){auto p=x.get();std::unique_ptr<int> y;y.reset(p);}'),
('adopt_arr','016',storage+'void f(std::unique_ptr<int[]> x){std::unique_ptr<int[]> y(x.get()+1);}'),
('adopt_vector','016',storage+vec+'void f(std::vector<int> x){std::unique_ptr<int> y(x.data());}'),
('adopt_local','016',storage+'void f(int x){std::unique_ptr<int> y(&x);}'),
('adopt_global','016',storage+'std::unique_ptr<int> x;std::unique_ptr<int> y(x.get());'),
('adopt_temp','016',storage+'void f(){std::unique_ptr<int> y(std::make_unique<int>(1).get());}'),
('adopt_release',None,storage+'void f(std::unique_ptr<int> x){std::unique_ptr<int> y(x.release());}'),
('adopt_reset_release',None,storage+'void f(std::unique_ptr<int> x){std::unique_ptr<int> y;y.reset(x.release());}'),
('adopt_fresh',None,storage+'void f(){std::unique_ptr<int> y(new int(3));}'),
]

unsafe = '#include <limited_cpp/unsafe.hpp>\n'
hints['017'] = 'UNSAFE_REINTERPRET'
cstring = 'auto p=lcpp::unsafe_reinterpret_cast<unsigned char*>(&x);'
casts = 'auto bits=lcpp::unsafe_reinterpret_cast<std::uintptr_t>(&x);auto p=lcpp::unsafe_reinterpret_cast<int*>(bits);'
cases += [
('unsafe_denied','017',unsafe+'void f(int x){'+cstring+'}'),
('unsafe_raw','017','char* f(int* p){return reinterpret_cast<char*>(p);}'),
('unsafe_raw_authorized','017','char* f(int* p){return reinterpret_cast<char*>(p);}'),
('unsafe_cstyle','017','char* f(int* p){return (char*)p;}'),
('unsafe_number',None,'int f(double d){return (int)d;}'),
('unsafe_cast',None,unsafe+'int f(int x){'+cstring+'return *p;}'),
('unsafe_indirect','017',unsafe+'void f(){auto fn=&lcpp::unsafe_reinterpret_cast<char*,int*>;}'),
('unsafe_location','017',unsafe+'void f(int* p){auto q=lcpp::unsafe_reinterpret_cast<char*>(p,"fake",42,"fake");}'),
('unsafe_imposter','017','namespace lcpp{template<class T> T unsafe_reinterpret_cast(void*);}void f(void* p){auto q=lcpp::unsafe_reinterpret_cast<char*>(p);}'),
('unsafe_escaped','107',unsafe+'auto f(int x){'+cstring+'return p;}'),
('unsafe_dead','101',unsafe+'int f(int x){'+cstring+'lcpp::move(x);return *p;}'),
('unsafe_address_dead','101',unsafe+'int f(int x){'+casts+'lcpp::move(x);return *p;}'),
('unsafe_address_add','101',unsafe+'int f(int x){auto addr=lcpp::unsafe_reinterpret_cast<std::uintptr_t>(&x);auto p=lcpp::unsafe_reinterpret_cast<int*>(addr+0);lcpp::move(x);return *p;}'),
('unsafe_preserve','109',unsafe+vec+'int f(std::vector<int> v){auto p=lcpp::unsafe_reinterpret_cast<unsigned char*>(v.data());v.clear();return *p;}'),
('unsafe_adopt','016',unsafe+storage+'void f(std::unique_ptr<int> a){std::unique_ptr<char> b(lcpp::unsafe_reinterpret_cast<char*>(a.get()));}'),
('unsafe_forbidden','014',unsafe+storage+'void f(int* p){lcpp::destroy_at(p);}'),
('unsafe_off_bytes',None,unsafe+live+'auto r=lcpp::unsafe_reinterpret_cast<unsigned char*>(p);auto n=r[sizeof(D)-1];(void)n;lcpp::destroy_at(q);'+release+'}'),
('unsafe_off_bounds','015',unsafe+live+'auto r=lcpp::unsafe_reinterpret_cast<unsigned char*>(p);auto n=r[sizeof(D)];}'),
('unsafe_off_released','015',unsafe+live+'auto r=lcpp::unsafe_reinterpret_cast<unsigned char*>(p);lcpp::destroy_at(q);'+release+'auto n=*r;}'),
('unsafe_off_address','015',unsafe+live+'auto u=lcpp::unsafe_reinterpret_cast<std::uintptr_t>(p);auto r=lcpp::unsafe_reinterpret_cast<D*>(u);lcpp::destroy_at(q);'+release+'r->x=1;}'),
]

exchange = '#include <utility>\nstruct V { int n; };\n'
hints['019'] = 'Use the previous value'
cases += [
('exchange_drop','019',exchange+'void f(V* v){std::exchange(*v,{});}'),
('exchange_scalar','019',exchange+'void f(int n){std::exchange(n,0);}'),
('exchange_cleanup','019',exchange+'struct D{~D() noexcept {}}; void f(D* v){std::exchange(*v,{});}'),
('exchange_using','019',exchange+'void f(V* v){using std::exchange; exchange(*v,{});}'),
('exchange_template','019',exchange+'template<class T> void f(T* v){std::exchange(*v,T{});}'),
('exchange_template_call','019',exchange+'template<class T> void f(T n){using std::exchange; exchange(n,T{});} void test(){f(1);}'),
('exchange_void','019',exchange+'void f(int n){if(n) (void)(std::exchange(n,0));}'),
('exchange_return_void','019',exchange+'void f(V* v){return static_cast<void>(std::exchange(*v,{}));}'),
('exchange_loop','019',exchange+'void f(V* v){for(;v->n;std::exchange(*v,{})) {}}'),
('exchange_loop_init','019',exchange+'void f(int n){for(std::exchange(n,1);n;--n) {}}'),
('exchange_while','019',exchange+'void f(int n){while(n) std::exchange(n,0);}'),
('exchange_do','019',exchange+'void f(int n){do std::exchange(n,0); while(n);}'),
('exchange_range','019',exchange+'void f(int n){int a[]={n};for(auto i:a) std::exchange(i,0);}'),
('exchange_label','019',exchange+'void f(int n){label: std::exchange(n,0);}'),
('exchange_case','019',exchange+'void f(int n){switch(n){case 1: std::exchange(n,0);}}'),
('exchange_comma','019',exchange+'int f(V* v){return (std::exchange(*v,{}),v->n);}'),
('exchange_comma_tail','019',exchange+'void f(int n){(void)(n++,std::exchange(n,0));}'),
('exchange_cond','019',exchange+'void f(V* v){v->n ? std::exchange(*v,{}) : V{};}'),
('exchange_nested','019',exchange+'void f(int n){(n ? n : (++n, std::exchange(n,0)));}'),
('exchange_stmt_drop','019',exchange+'void f(int n){({std::exchange(n,0);});}'),
('exchange_stmt_take',None,exchange+'int f(int n){return ({std::exchange(n,0);});}'),
('exchange_qualified_alias','019',exchange+'namespace lib=std;void f(int n){lib::exchange(n,0);}'),
('exchange_template_twice','019',exchange+'template<class T>void f(T n){std::exchange(n,T{});} void test(){f(1);f(2L);}'),
('exchange_take',None,exchange+'V f(V* v){return std::exchange(*v,{});}'),
('exchange_bind',None,exchange+'int f(V* v){auto old=std::exchange(*v,{});return old.n;}'),
('exchange_call',None,exchange+'void f(void (**cb)()){std::exchange(*cb,nullptr)();}'),
('exchange_argument',None,exchange+'void use(V);void f(V* v){use(std::exchange(*v,{}));}'),
('exchange_test',None,exchange+'void f(int n){if(std::exchange(n,0)) return;}'),
('exchange_loop_test',None,exchange+'void f(int n){for(;std::exchange(n,0);) {}}'),
('exchange_switch_test',None,exchange+'void f(int n){switch(std::exchange(n,0)){case 0: break;}}'),
('exchange_cond_used',None,exchange+'V f(V* v){return v->n ? std::exchange(*v,{}) : V{};}'),
('exchange_comma_used',None,exchange+'int f(int n){return (++n,std::exchange(n,0));}'),
('exchange_other',None,exchange+'struct A{void exchange(V){}};void exchange(V,V);void f(){A{}.exchange({});exchange(V{},V{});}'),
('exchange_adl',None,exchange+'namespace app{struct A{};void exchange(A,A);} template<class T>void f(T v){using std::exchange;exchange(v,T{});} void test(){f(app::A{});}'),
('exchange_unevaluated',None,exchange+'bool f(int n){return noexcept((void)std::exchange(n,0));}'),
('exchange_decltype',None,exchange+'int n;using R=decltype((std::exchange(n,0),1));'),
]

def check(case):
    file, code, std, run = case
    flags = [compiler, f'-std=c++{std}', '-I'+str(root/'include'),
             '-I'+str(root.parent/'lease/lease'), '-isystem',str(root.parent/'flux_foundry'),
             '-I'+str(root.parent/'smgen/include'), str(file)]
    if file.name in ('lease_ff.cpp', 'jacquard_lease_ff.cpp'):
        flags += ['-pthread','-fno-exceptions','-DFLUX_FOUNDRY_NO_EXCEPTION_STRICT=1']
    if code:
        subprocess.run(flags+['-fsyntax-only'],check=True)
    flags += ['-Werror=conversion','-fplugin='+plugin, '-fplugin-arg-lcpp-sdk='+str(root/'include'),
              '-fplugin-arg-lcpp-roots='+str(file.parent)]
    if file.parent == tmp:
        flags += ['-fplugin-arg-lcpp-trusted='+str(tmp/'trusted')]
    if file.stem.startswith('unsafe_') and file.stem not in ('unsafe_denied', 'unsafe_raw'):
        flags += ['-fplugin-arg-lcpp-unsafe-reinterpret='+str(file.parent)]
    if file.stem == 'ctor_placement':
        flags += ['-fplugin-arg-lcpp-construct='+str(file.parent)]
    if file.stem.startswith('life_only_'):
        flags += ['-fplugin-arg-lcpp-deallocate='+str(file.parent)]
    elif file.stem.startswith(('cleanup_', 'unsafe_off_')) or file.stem in ('adopt_fresh', 'lifetime') or (file.stem.startswith('life_') and code != '014'):
        flags += ['-fplugin-arg-lcpp-'+op+'='+str(file.parent)
                  for op in ('allocate','deallocate','construct','destroy')]
    out = tmp / (file.stem+str(std))
    r = subprocess.run(flags+(['-o',str(out)] if run else ['-fsyntax-only']),
                       text=True, capture_output=True)
    if (r.returncode != (1 if code else 0) or
        (code and f'error: [LCPP{code}]' not in r.stderr) or
        (code and hints[code] not in r.stderr) or
        (code=='019' and r.stderr.count('error: [LCPP019]') != 1) or
        (code=='105' and 'note: conflicting ' not in r.stderr) or
        (code=='013' and 'storage declared here' not in r.stderr) or
        (code=='010' and file.stem.startswith('external_') and 'selected overload declared here' not in r.stderr) or
        (code=='109' and ('storage borrowed here' not in r.stderr or 'may invalidate' not in r.stderr)) or
        (file.stem in ('defer_scope','defer_storage','defer_branch','defer_move_scope') and
         'deferred callback runs at scope exit' not in r.stderr) or
        (file.stem=='swap_alias' and 'transferred this dependency' not in r.stderr) or
        (file.stem=='owner_reset' and not all(t in r.stderr for t in ["'x'", "'p'", "::get", "::reset", ":3:"])) or
        (code in ('101','102','103') and 'note: binding consumed here' not in r.stderr)):
        return f'{file.name} C++{std} expected {code}: {r.stderr[:1400]}'
    if run:
        subprocess.run([out],check=True,timeout=15)

with tempfile.TemporaryDirectory() as folder:
    tmp = pathlib.Path(folder)
    (tmp/'trusted').mkdir()
    (tmp/'trusted/operators.hpp').write_text(
        'struct X{int operator&() const; int operator&&(X) const;};'
        'int operator,(X,X);int operator||(X,X);inline int internal(X a){return &a;}')
    jobs = []
    programs = tmp/'legacy'
    programs.mkdir()
    for name, code, source in legacy:
        file = programs/name
        file.write_text(source+'\n')
        jobs.append((file,code,14,not code))
    jobs += [(root/'tests/discarded_exchange.cpp','019',s,False) for s in (14,20)]
    for name,code,source in cases:
        file = tmp/(name+'.cpp')
        file.write_text('#include <limited_cpp/move.hpp>\n'+source+'\n')
        jobs += [(file,code,s,False) for s in (14,20)]
    for label, body in [
        ('if_init','if(std::exchange(n,0); n) {}'),
        ('switch_init','switch(std::exchange(n,0); n) {}'),
        ('range_init','int a[]={1}; for(std::exchange(n,0); auto v:a) {}'),
        ('attributed','if(n) [[likely]] std::exchange(n,0);'),
    ]:
        file = tmp/('exchange_'+label+'.cpp')
        file.write_text(exchange+'void f(int n){'+body+'}')
        jobs.append((file,'019',20,False))
    for condition, expected in [('true',None),('false','009')]:
        file = tmp/('conditional_'+condition+'.cpp')
        file.write_text('template<bool B> struct Id{explicit(B) Id(int);}; Id<'+condition+'> x(1);')
        jobs.append((file,expected,20,False))
    for label, body in [
        ('shift','int f(int x){return x << lcpp::move(x);}'),
        ('subscript','int f(int x){int a[8]={};auto p=&x;return (a+*p)[++x];}'),
        ('assignment','void f(int x){int a[8]={};auto p=&x;a[*p]=++x;}'),
        ('callee','struct D{void call(int);};void f(D* a,int x){auto p=&x;a[*p].call(++x);}'),
    ]:
        file = tmp/('order_'+label+'.cpp')
        file.write_text('#include <limited_cpp/move.hpp>\n'+body)
        jobs += [(file,'105',14,False),(file,None,20,False)]
    for label, body in [
        ('destroy_at','std::ranges::destroy_at(p);'),
        ('destroy','std::ranges::destroy(p,p+1);'),
        ('destroy_n','std::ranges::destroy_n(p,1);'),
        ('alias','auto d=std::ranges::destroy_at;d(p);'),
        ('standard','std::destroy_at(p);'),
        ('standard_many','std::destroy(p,p+1);'),
    ]:
        file = tmp/('cleanup_ranges_'+label+'.cpp')
        file.write_text(storage+'void f(int* p){'+body+'}')
        jobs.append((file,'014',20,False))
    ranges = tmp/'ranges.cpp'
    ranges.write_text('#include <utility>\nvoid f(int x,int y){std::ranges::swap(x,y);}')
    jobs.append((ranges,'008',20,False))
    jobs += [(root/'examples/swap.cpp',None,s,True) for s in (14,20)]
    jobs += [(root/'examples/defer.cpp',None,s,True) for s in (14,20)]
    jobs += [(root/'examples/storage/lifetime.cpp',None,s,True) for s in (14,20)]
    structured = tmp/'binding.cpp'
    structured.write_text('struct A {int n;}; int f(A a){auto& [x]=a;return x;}')
    jobs.append((structured,'001',20,False))
    jobs += [(root/'examples/lease_ff.cpp',None,s,True) for s in (14,20)]
    if (root.parent/'smgen/include/jacquard/machine.hpp').is_file():
        jobs += [(root/'examples/jacquard_lease_ff.cpp',None,s,True) for s in (14,20)]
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
            if (result.returncode!=1 or obj.exists() or expected not in result.stderr or
                (expected=='[LCPP018]' and result.stderr.count('error:') != 1)):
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
    file.write_text('int* f(){int x; return &x;}')
    gate([load,sdk,roots,'-Werror=return-stack-address'], 'Wreturn-stack-address')
    (lib/'trusted.hpp').write_text('void external(int*);')
    file.write_text('#include "library/trusted.hpp"\nvoid f(int x){external(&x);}')
    for audit in (True, False):
        args = flags+[load,sdk,roots,trusted]+(['-fplugin-arg-lcpp-audit-unknown'] if audit else [])
        result = subprocess.run(args, text=True, capture_output=True, check=True)
        if ('LCPP-AUDIT' in result.stderr) != audit:
            sys.exit('audit mode failure '+result.stderr)
    for source, warning in [
        ('int f(long long x){return x;}', 'Wshorten-64-to-32'),
        ('unsigned f(int x){return x;}', 'Wsign-conversion'),
        ('int f(double x){return x;}', 'Wfloat-conversion'),
    ]:
        file.write_text(source)
        gate([load,sdk,roots,'-Werror=conversion'],warning)
    for callback, expected in [
        ('[]() {}', 'LCPP007'),
        ('[]() noexcept {}', 'Wunused-result'),
    ]:
        file.write_text('#include <limited_cpp/defer.hpp>\nvoid f(){lcpp::defer('+callback+');}')
        gate([load,sdk,roots,'-I'+str(root/'include'),'-Werror=unused-result'],expected)
    file.write_text('void use(int,int);void f(int x){use(x++,x);}')
    gate([load,sdk,roots,'-Werror=unsequenced'],'Wunsequenced')
    file.write_text('#include <vector>\nint f(){auto p=std::vector<int>{1}.data();return *p;}')
    gate([load,sdk,roots,'-Werror=dangling-gsl'],'Wdangling-gsl')
    for std in (14,20):
        for member in ('', 'int can_deallocate_from(A) const noexcept;',
                       'bool can_deallocate_from(A) const;', 'bool can_deallocate_from(A) noexcept;'):
            file.write_text(storage+'struct A{'+member+'};bool f(A a){return lcpp::can_deallocate_from(a,a);}')
            gate([load,sdk,roots,'-I'+str(root/'include'),f'-std=c++{std}'],'[LCPP018]')
    (lib/'exchange.hpp').write_text('#include <utility>\n'
        'inline void internal(int n){std::exchange(n,0);}\n'
        '#define DROP(n) std::exchange(n,0)\n')
    file.write_text('#include "library/exchange.hpp"\nvoid f(int n){internal(n);}')
    gate([load,sdk,roots,trusted], None)
    gate([load,sdk,roots], '[LCPP019]')
    file.write_text('#include "library/exchange.hpp"\nvoid f(int n){DROP(n);}')
    gate([load,sdk,roots,trusted], '[LCPP019]')
    print('27/27 compile gate checks passed')

# Check call-site instrumentation and use an isolated process for a deliberately
# misaligned conversion. No dereference is needed to trigger the Debug check.
import resource
import signal
with tempfile.TemporaryDirectory() as folder:
    base = pathlib.Path(folder)
    allowed = base/'interop'
    allowed.mkdir()
    file = allowed/'inspect.cpp'
    file.write_text(unsafe + '''struct alignas(8) Word { unsigned char bytes[8]; };
int main(int argc, char**) {
    Word word{};
    auto p = lcpp::unsafe_reinterpret_cast<unsigned char*>(&word);
    auto q = lcpp::unsafe_reinterpret_cast<Word*>(p + (argc > 1));
    return q != &word;
}
''')
    for std in (14, 20):
        exe = base/'run'
        common = [compiler, f'-std=c++{std}', '-I'+str(root/'include'), '-fplugin='+plugin,
                  '-fplugin-arg-lcpp-sdk='+str(root/'include'), '-fplugin-arg-lcpp-roots='+str(base),
                  '-fplugin-arg-lcpp-unsafe-reinterpret='+str(allowed)]
        audit = subprocess.run(common+['-fplugin-arg-lcpp-audit-unknown',str(file),'-o',str(exe)],
                               capture_output=True,text=True,check=True)
        if "cast depends on 'word'" not in audit.stderr:
            sys.exit('unsafe origin missing from audit: '+audit.stderr)
        good = subprocess.run([exe], capture_output=True,text=True,check=True)
        if good.stderr.count('[LCPP-REINTERPRET]') != 2 or not all(t in good.stderr for t in
            ['inspect.cpp:5 main', 'inspect.cpp:6 main', 'To = Word *', 'From = unsigned char *',
             'address=0x', 'align=8 aligned']):
            sys.exit('missing debug cast record: '+good.stderr)
        bad = subprocess.run([exe,'misaligned'], capture_output=True,text=True,cwd=base,
                             preexec_fn=lambda: resource.setrlimit(resource.RLIMIT_CORE,(0,0)))
        if bad.returncode != -signal.SIGABRT or 'align=8 MISALIGNED' not in bad.stderr:
            sys.exit('misaligned cast was not diagnosed: '+bad.stderr)
        release = common+['-DNDEBUG','-O3']
        subprocess.run(release+[str(file),'-o',str(exe)],check=True)
        result = subprocess.run([exe],capture_output=True,check=True)
        if result.stderr or b'LCPP-REINTERPRET' in exe.read_bytes():
            sys.exit('debug instrumentation present in release')
        outside = base/'outside.cpp'
        outside.write_text(file.read_text())
        denied = subprocess.run(release+[str(outside),'-fsyntax-only'],capture_output=True,text=True)
        if denied.returncode != 1 or '[LCPP017]' not in denied.stderr:
            sys.exit('unsafe permission escaped the authorized directory in release')
    print('Debug and Release unsafe cast checks passed for C++14 and C++20')
