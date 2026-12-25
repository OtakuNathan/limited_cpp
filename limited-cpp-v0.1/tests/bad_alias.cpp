using Ref = int&;
void f(Ref x) { ++x; }
int main(){int i=0;f(i);}
