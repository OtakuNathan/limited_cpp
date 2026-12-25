struct X { X()=default; X(X&&) {} }; int main(){X x; X y(static_cast<X&&>(x));}
