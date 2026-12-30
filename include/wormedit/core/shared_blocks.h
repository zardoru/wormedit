#pragma once

#include <wormedit/core/shared_records.h>

#include <cstdint>
#include <iterator>
#include <limits>
#include <ranges>

namespace wormedit {

// A long list of values with IDs, held in blocks that copies share. Changing a value
// clones only its block, so a document and its Undo steps hold one copy of everything
// an edit left alone. Values are read-only in place: a change goes through `update`,
// or through `to_vector` and back when it touches most of the list.
template <class Value>
class shared_blocks_t {
    using id_type = decltype(Value::id);
    static constexpr std::size_t block_size = 256;
    struct block_t {
        shared_records_t<Value> values;
        // Every ID in the block lies between these, so that a search skips most blocks.
        // Erasing a value leaves them as they were.
        std::uint64_t lowest{std::numeric_limits<std::uint64_t>::max()}, highest{};
        void include(id_type id) {
            lowest = std::min(lowest, id.value);
            highest = std::max(highest, id.value);
        }
    };

  public:
    using value_type = Value;
    class const_iterator {
      public:
        using iterator_concept = std::forward_iterator_tag;
        using iterator_category = std::forward_iterator_tag;
        using value_type = Value;
        using difference_type = std::ptrdiff_t;
        using pointer = const Value*;
        using reference = const Value&;
        const_iterator() = default;
        auto operator*() const -> reference { return *value_; }
        auto operator->() const -> pointer { return value_; }
        auto operator++() -> const_iterator& {
            if (++value_ == block_->values.data() + block_->values.size()) *this = {block_ + 1, last_};
            return *this;
        }
        auto operator++(int) -> const_iterator { auto old = *this; ++*this; return old; }
        auto operator==(const const_iterator& other) const -> bool { return value_ == other.value_; }

      private:
        friend class shared_blocks_t;
        const_iterator(const block_t* block, const block_t* last, std::size_t index = 0)
            : block_(block), last_(last), value_(block == last ? nullptr : block->values.data() + index) {}
        const block_t* block_{};
        const block_t* last_{};
        const Value* value_{};
    };
    using iterator = const_iterator;
    using range_t = std::ranges::subrange<const_iterator>;

    shared_blocks_t() = default;
    shared_blocks_t(std::initializer_list<Value> values) : shared_blocks_t(std::vector<Value>(values)) {}
    shared_blocks_t(std::vector<Value> values) {
        blocks_.reserve(values.size() / block_size + 1);
        for (auto& value : values) push_back(std::move(value));
    }
    [[nodiscard]] auto to_vector() const -> std::vector<Value> {
        std::vector<Value> result;
        result.reserve(size_);
        result.insert(result.end(), begin(), end());
        return result;
    }

    [[nodiscard]] auto size() const noexcept -> std::size_t { return size_; }
    [[nodiscard]] auto empty() const noexcept -> bool { return size_ == 0; }
    [[nodiscard]] auto begin() const -> const_iterator { return at_block(0); }
    [[nodiscard]] auto end() const -> const_iterator { return at_block(blocks_.size()); }
    [[nodiscard]] auto front() const -> const Value& { return blocks_.front().values.front(); }
    [[nodiscard]] auto back() const -> const Value& { return blocks_.back().values.back(); }
    [[nodiscard]] auto find(id_type id) const -> const_iterator {
        for (std::size_t block = 0; block < blocks_.size(); ++block) {
            if (id.value < blocks_[block].lowest || id.value > blocks_[block].highest) continue;
            const auto& values = blocks_[block].values.read();
            const auto found = std::ranges::find(values, id, &Value::id);
            if (found != values.end())
                return {blocks_.data() + block, blocks_.data() + blocks_.size(),
                    static_cast<std::size_t>(found - values.begin())};
        }
        return end();
    }

    void push_back(Value value) {
        if (blocks_.empty() || blocks_.back().values.size() >= block_size) {
            blocks_.emplace_back();
            if (blocks_.size() > 1) blocks_.back().values.reserve(block_size);
        }
        blocks_.back().include(value.id);
        blocks_.back().values.push_back(std::move(value));
        ++size_;
    }
    // `change` may not keep the reference it gets.
    template<class Change> void update(const_iterator where, Change change) {
        auto& block = block_at(where);
        block.values.update(static_cast<std::size_t>(where.value_ - std::as_const(block.values).data()),
            [&](Value& value) { change(value); block.include(value.id); });
    }
    template<class Predicate> auto erase_if(Predicate matches) -> std::size_t {
        std::size_t erased{};
        for (auto& block : blocks_) erased += block.values.erase_if(matches);
        std::erase_if(blocks_, [](const auto& block) { return block.values.empty(); });
        size_ -= erased;
        return erased;
    }
    void erase(id_type id) {
        const auto found = find(id);
        if (found == end()) return;
        auto& block = block_at(found);
        block.values.erase_if([&](const Value& value) { return value.id == id; });
        if (block.values.empty()) blocks_.erase(blocks_.begin() + (&block - blocks_.data()));
        --size_;
    }

    // What is left of two versions of a list once the blocks they share at either end are set aside.
    [[nodiscard]] static auto differing(const shared_blocks_t& left, const shared_blocks_t& right)
        -> std::pair<range_t, range_t> {
        const auto shorter = std::min(left.blocks_.size(), right.blocks_.size());
        std::size_t first{}, last{};
        while (first < shorter && left.blocks_[first].values.shares_buffer(right.blocks_[first].values)) ++first;
        while (last < shorter - first && left.blocks_[left.blocks_.size() - 1 - last].values.shares_buffer(
            right.blocks_[right.blocks_.size() - 1 - last].values)) ++last;
        const auto range = [&](const shared_blocks_t& list) {
            return range_t{list.at_block(first), list.at_block(list.blocks_.size() - last)};
        };
        return {range(left), range(right)};
    }
    [[nodiscard]] auto operator==(const shared_blocks_t& other) const -> bool {
        if (size_ != other.size_) return false;
        const auto [left, right] = differing(*this, other);
        return std::ranges::equal(left, right);
    }

  private:
    [[nodiscard]] auto at_block(std::size_t block) const -> const_iterator {
        return {blocks_.data() + block, blocks_.data() + blocks_.size()};
    }
    [[nodiscard]] auto block_at(const_iterator where) -> block_t& {
        return blocks_[static_cast<std::size_t>(where.block_ - blocks_.data())];
    }
    std::vector<block_t> blocks_; // None is empty.
    std::size_t size_{};
};

} // namespace wormedit
