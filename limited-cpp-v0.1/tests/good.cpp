struct ReadLease { int token; };
struct Value {
  Value() = default;
  Value(const Value&) = delete;
  Value(Value&&) noexcept {}
};
int get(ReadLease v) { return v.token; }
int main() { auto f = [x=1]() {return x;}; return get({f()})!=1; }
