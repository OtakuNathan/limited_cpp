#include <atomic>
int main(){ std::atomic<int> a(1); return a.load(); }
