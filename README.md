# Limited C++ v0.3

**Less is more. 万物皆值，权限亦然。**

一个在 Clang 19 编译期间检查业务代码的 C++ 方言原型。插件只读取 AST 和函数内 CFG，错误由 Clang 直接报告。合法程序沿用标准 C++ 的 ABI、析构和优化流程。

```cpp
#include <limited_cpp/move.hpp>
#include <memory>

int read(std::unique_ptr<int> p) { return *p; }

int main() {
    auto p = std::make_unique<int>(42);
    int answer = read(lcpp::move(p));
    // 再访问 p 或给它赋值都会报错。
    return answer != 42;
}
```

## v0.3 Local reasoning

Use `<limited_cpp/swap.hpp>` and `lcpp::swap(a, b)` on complete live local values. An exchange moves the values and the dependencies they carry. Borrow internal storage again after structural changes. See [checked exchange](examples/swap.cpp), [contracts](docs/contracts.md) and [diagnostic repairs](docs/diagnostics.md).

For [scope cleanup](examples/defer.cpp), include `<limited_cpp/defer.hpp>`. Bind
`auto guard = lcpp::defer([p]() noexcept { release(p); });` to allow cancellation,
or use `LCPP_DEFER([p]() noexcept { release(p); });` for unconditional cleanup.


[存储示例](examples/storage/lifetime.cpp) 使用 `<limited_cpp/storage.hpp>`。分配、构造、析构、归还存储分别授权。`destroy_at` 只结束对象生命周期，`deallocate` 只归还已清理的存储。手动析构和释放只允许使用 SDK 入口。保留 RAII，禁止将已知借用交给 `unique_ptr` 接管。参见[权限配置](docs/contracts.md#storage-and-object-lifetime)。

[指针转换示例](examples/interop/inspect.cpp) 使用 `lcpp::unsafe_reinterpret_cast`。CMake 用 `UNSAFE_REINTERPRET` 按目录授权。Debug 记录转换位置、类型和地址，目标地址未对齐时终止。定义 `NDEBUG` 后移除运行时插桩。参见[权限与来源审计](docs/contracts.md#checked-reinterpretation)。

CMake adds `-Werror=dangling-gsl`, `-Werror=conversion`, `-Werror=unsequenced` and `-Werror=return-stack-address` to checked C++ targets. Add `AUDIT_UNKNOWN` to `limited_cpp_enable` for optional external-call remarks. The [storage experiment](bench/storage/README.md) is separate from the SDK.

## 在本机运行

Linux、Clang 和 LLVM 19.1.7、CMake 3.27+、Ninja、Python 3。已测试 Debian 13 的 clang-19、llvm-19-dev、libclang-cpp19 和 libclang-19-dev。完整验收需要相邻的 `../lease`、`../flux_foundry` 源码。插件和基础样例不依赖这两个仓库。

```sh
./verify.sh
./tests/verify_modes.sh
./build/example14
./build/example20
```

如果缺少 Clang C++ 开发头文件，脚本用 apt 下载与 clang-19 同版本的 libclang-19-dev，解压到构建目录的 sdk 子目录，不安装系统包。已有开发头文件也可以直接构建。

```sh
cmake -S . -B build -G Ninja -DCMAKE_CXX_COMPILER=clang++-19
cmake --build build
ctest --test-dir build -V
```

非系统路径可用 `-DCLANG_HEADERS=/path/to/include` 指定包含 clang/Frontend 的目录。插件本身用 C++17，业务样例和诊断测试覆盖 C++14、C++20。Python 只参与验收。仓库保留 v0.1 的 Python launcher、验收用例和 dynamic_array.h。

## 接入业务目标

在使用同版本 Clang 的 CMake 工程中从源码引入。ROOTS 应覆盖业务源码及业务头文件。TRUSTED 可选，只列出经过审查的底层实现目录。

```cmake
add_subdirectory(../limited_cpp limited_cpp-build)
add_executable(app app/main.cpp)
limited_cpp_enable(app ROOTS app include TRUSTED app/detail/runtime)
```

只检查启用插件的 C++ 编译目标。主源文件必须位于检查范围内。路径按真实目录边界解析，宏按展开位置检查。范围外的头文件默认交给普通 C++，因此构建配置和目录划分需要独立审核。插件更新会使受检目标重新编译。

用 `std::exchange(slot, next)` 取出旧值时，可以返回旧值、传给其他函数或直接调用取出的回调。只想更新状态时，使用类型提供的具名操作或直接给标量赋值。

下面的例子中，`take` 返回旧字符串，`reset` 丢弃旧值，只有后者会触发 LCPP019。

```sh
clang++-19 -std=c++14 -Werror=conversion -Werror=dangling-gsl -Werror=unsequenced -Werror=return-stack-address -fsyntax-only -fplugin="$PWD/build/lcpp.so" \
  -Xclang -add-plugin -Xclang lcpp \
  -fplugin-arg-lcpp-sdk="$PWD/include" \
  -fplugin-arg-lcpp-roots="$PWD/tests" \
  tests/discarded_exchange.cpp
```

## 验收与阅读

- [语言契约与边界](docs/contracts.md) · [诊断手册](docs/diagnostics.md)
- [指针、unique_ptr、算法](examples/demo.cpp) · [Lease、FF、稳定 Owner 与可复用槽位](examples/lease_ff.cpp)
- [规则测试](tests/check.py) 先用普通 Clang 确认负例合法，再要求插件给出指定错误。单独验证加载失败、配置、头文件、宏和目标文件生成。
- 在根目录执行 `./bench/lcpp.sh` 复跑 [lcpp::move 与 LTO 基准](bench/README.md)。性能数据只描述样例，静态契约无须依赖 LTO。

## License

[MIT](LICENSE) © 2026 Nathan Wu
