int main(){int i=0;auto f=[&]{return i;};return f();}
