#include "indirect_owner_fixture.h"

#include <wormedit/core/indirect.h>

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <type_traits>
#include <utility>
#include <vector>

using wormedit::indirect_t;

TEST_CASE("An indirect value starts value-initialized and copies deeply", "[core][indirect]") {
    indirect_t<std::vector<int>> first;
    CHECK(first->empty());
    first->push_back(4);

    auto copy = first;
    copy->push_back(5);
    CHECK(*first == std::vector<int>{4});
    CHECK(*copy == std::vector<int>{4, 5});

    copy = first;
    CHECK(copy == first);
}

TEST_CASE("An indirect value compares and constructs like its value", "[core][indirect]") {
    const indirect_t<std::string> left{std::in_place, 3, 'a'};
    const indirect_t<std::string> right{std::string{"aaa"}};
    CHECK(left == right);
    CHECK_FALSE(left == indirect_t<std::string>{std::string{"b"}});
    static_assert(std::is_same_v<decltype(*left), const std::string&>);
    static_assert(std::is_same_v<decltype(left.operator->()), const std::string*>);
}

TEST_CASE("A moved-from indirect value is valueless until assigned", "[core][indirect]") {
    indirect_t<std::string> source{std::string{"kept"}};
    auto target = std::move(source);
    CHECK(source.valueless_after_move()); // NOLINT(bugprone-use-after-move)
    CHECK(*target == "kept");

    source = target;
    CHECK_FALSE(source.valueless_after_move());
    CHECK(*source == "kept");

    auto other = indirect_t<std::string>{std::string{"swap"}};
    swap(source, other);
    CHECK(*source == "swap");
    CHECK(*other == "kept");
}

TEST_CASE("An owner boxes a forward-declared slice with value semantics", "[core][indirect]") {
    indirect_owner_t owner;
    CHECK(slice_label(owner) == "default");

    auto copy = owner;
    CHECK(copy == owner);
    set_slice_label(copy, "edited");
    CHECK(slice_label(owner) == "default");
    CHECK_FALSE(copy == owner);

    owner = std::move(copy);
    CHECK(slice_label(owner) == "edited");
}
