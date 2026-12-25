#include <mutex>
using M = std::mutex;
int main(){M m; m.lock();m.unlock();}
