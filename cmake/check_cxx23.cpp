// A standalone toolchain check shared by CMake and the quick edit tests.
#include <expected>
#include <functional>

int main() {
    std::expected<int, int> value{1};
    auto add = std::bind_back([](int a, int b) { return a + b; }, 2);
    return add(*value) == 3 ? 0 : 1;
}
