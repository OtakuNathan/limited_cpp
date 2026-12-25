template<class T> using Ref=T&; void f(Ref<int> v){++v;} int main(){int x=0;f(x);}
