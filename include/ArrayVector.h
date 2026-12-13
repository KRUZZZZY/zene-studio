/*
 * ArrayVector.h
 *
 * Copyright (c) 2023 Dominic Clark
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

#ifndef LMMS_ARRAY_VECTOR_H
#define LMMS_ARRAY_VECTOR_H

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <iterator>
#include <memory>
#include <new>
#include <stdexcept>
#include <utility>
#include <type_traits>

namespace lmms {

/**
 * A container that stores up to a maximum of `N` elements of type `T` directly
 * within itself, rather than separately on the heap. Useful when a dynamically
 * resizeable container is needed for use in real-time code. Can be thought of
 * as a hybrid between `std::array` and `std::vector`. The interface follows
 * that of `std::vector` - see standard C++ documentation.
 *
 * TODO C++26: Replace uses of this class with std::inplace_vector
 */
template<typename T, std::size_t N>
class ArrayVector
{
public:
	using size_type = std::size_t;
	using difference_type = std::ptrdiff_t;
	using value_type = T;
	using reference = T&;
	using const_reference = const T&;
	using pointer = T*;
	using const_pointer = const T*;
	using iterator = pointer;
	using const_iterator = const_pointer;
	using reverse_iterator = std::reverse_iterator<iterator>;
	using const_reverse_iterator = std::reverse_iterator<const_iterator>;

	ArrayVector() = default;

	ArrayVector(const ArrayVector& other) noexcept(std::is_nothrow_copy_constructible_v<T>) :
		m_size{other.m_size}
	{
		std::uninitialized_copy(other.begin(), other.end(), begin());
	}

	ArrayVector(ArrayVector&& other) noexcept(std::is_nothrow_move_constructible_v<T>) :
		m_size{other.m_size}
	{
		std::uninitialized_move(other.begin(), other.end(), begin());
		other.clear();
	}

	ArrayVector(size_type count, const T& value) :
		m_size{count}
	{
		checkSize(count);
		std::uninitialized_fill_n(begin(), count, value);
	}

	explicit ArrayVector(size_type count) :
		m_size{count}
	{
		checkSize(count);
		std::uninitialized_value_construct_n(begin(), count);
	}

	template<std::input_iterator It>
	ArrayVector(It first, It last)
	{
		size_type constructed = 0;
		try {
			for (; first != last; ++first) {
				if (constructed == N) { throwLengthError(); }
				std::construct_at(begin() + constructed, *first);
				++constructed;
			}
		} catch (...) {
			std::destroy(begin(), begin() + constructed);
			throw;
		}
		m_size = constructed;
	}

	ArrayVector(std::initializer_list<T> il) :
		m_size{il.size()}
	{
		checkSize(il.size());
		std::uninitialized_copy(il.begin(), il.end(), begin());
	}

	~ArrayVector() { std::destroy(begin(), end()); }

	ArrayVector& operator=(const ArrayVector& other)
		noexcept(std::is_nothrow_copy_assignable_v<T> && std::is_nothrow_copy_constructible_v<T>)
	{
		if (this != &other) {
			const auto toAssign = std::min(other.size(), size());
			const auto assignedFromEnd = other.begin() + toAssign;
			const auto assignedToEnd = std::copy(other.begin(), other.begin() + toAssign, begin());
			std::destroy(assignedToEnd, end());
			std::uninitialized_copy(assignedFromEnd, other.end(), end());
			m_size = other.size();
		}
		return *this;
	}

	ArrayVector& operator=(ArrayVector&& other)
		noexcept(std::is_nothrow_move_assignable_v<T> && std::is_nothrow_move_constructible_v<T>)
	{
		if (this != &other) {
			const auto toAssign = std::min(other.size(), size());
			const auto assignedFromEnd = other.begin() + toAssign;
			const auto assignedToEnd = std::move(other.begin(), other.begin() + toAssign, begin());
			std::destroy(assignedToEnd, end());
			std::uninitialized_move(assignedFromEnd, other.end(), end());
			m_size = other.size();
			other.clear();
		}
		return *this;
	}

	ArrayVector& operator=(std::initializer_list<T> il)
	{
		checkSize(il.size());
		const auto toAssign = std::min(il.size(), size());
		const auto assignedFromEnd = il.begin() + toAssign;
		const auto assignedToEnd = std::copy(il.begin(), assignedFromEnd, begin());
		std::destroy(assignedToEnd, end());
		std::uninitialized_copy(assignedFromEnd, il.end(), end());
		m_size = il.size();
		return *this;
	}

	void assign(size_type count, const T& value)
	{
		checkSize(count);
		const auto temp = value;
		const auto toAssign = std::min(count, size());
		const auto toConstruct = count - toAssign;
		const auto assignedToEnd = std::fill_n(begin(), toAssign, temp);
		std::destroy(assignedToEnd, end());
		std::uninitialized_fill_n(assignedToEnd, toConstruct, temp);
		m_size = count;
	}

	template<std::input_iterator It>
	void assign(It first, It last)
	{
		const auto originalSize = m_size;
		size_type assigned = 0;
		try {
			for (; first != last; ++first) {
				if (assigned == N) { throwLengthError(); }
				if (assigned < originalSize) {
					begin()[assigned] = *first;
				} else {
					std::construct_at(begin() + assigned, *first);
				}
				++assigned;
			}
		} catch (...) {
			if (assigned > originalSize) {
				std::destroy(begin() + originalSize, begin() + assigned);
			}
			throw;
		}
		if (assigned < originalSize) { std::destroy(begin() + assigned, begin() + originalSize); }
		m_size = assigned;
	}

	reference at(size_type index)
	{
		if (index >= m_size) { throw std::out_of_range{"index out of range"}; }
		return data()[index];
	}

	const_reference at(size_type index) const
	{
		if (index >= m_size) { throw std::out_of_range{"index out of range"}; }
		return data()[index];
	}

	reference operator[](size_type index) noexcept
	{
		assert(index < m_size);
		return data()[index];
	}

	const_reference operator[](size_type index) const noexcept
	{
		assert(index < m_size);
		return data()[index];
	}

	reference front() noexcept { return operator[](0); }
	const_reference front() const noexcept { return operator[](0); }

	reference back() noexcept { return operator[](m_size - 1); }
	const_reference back() const noexcept { return operator[](m_size - 1); }

	pointer data() noexcept { return *std::launder(reinterpret_cast<T(*)[N]>(m_data)); }
	const_pointer data() const noexcept { return *std::launder(reinterpret_cast<const T(*)[N]>(m_data)); }

	iterator begin() noexcept { return data(); }
	const_iterator begin() const noexcept { return data(); }
	const_iterator cbegin() const noexcept { return data(); }

	iterator end() noexcept { return data() + m_size; }
	const_iterator end() const noexcept { return data() + m_size; }
	const_iterator cend() const noexcept { return data() + m_size; }

	reverse_iterator rbegin() noexcept { return std::reverse_iterator{end()}; }
	const_reverse_iterator rbegin() const noexcept { return std::reverse_iterator{end()}; }
	const_reverse_iterator crbegin() const noexcept { return std::reverse_iterator{cend()}; }

	reverse_iterator rend() noexcept { return std::reverse_iterator{begin()}; }
	const_reverse_iterator rend() const noexcept { return std::reverse_iterator{begin()}; }
	const_reverse_iterator crend() const noexcept { return std::reverse_iterator{cbegin()}; }

	bool empty() const noexcept { return m_size == 0; }
	bool full() const noexcept { return m_size == N; }
	size_type size() const noexcept { return m_size; }
	size_type max_size() const noexcept { return N; }
	size_type capacity() const noexcept { return N; }

	void clear() noexcept
	{
		std::destroy(begin(), end());
		m_size = 0;
	}

	iterator insert(const_iterator pos, const T& value) { return emplace(pos, value); }
	iterator insert(const_iterator pos, T&& value) { return emplace(pos, std::move(value)); }

	iterator insert(const_iterator pos, size_type count, const T& value)
	{
		checkAdditionalSize(count);
		assert(cbegin() <= pos && pos <= cend());
		const auto mutPos = begin() + (pos - cbegin());
		// uninitialized_fill_n destroys what it constructed if it throws
		const auto newEnd = std::uninitialized_fill_n(end(), count, value);
		try {
			std::rotate(mutPos, end(), newEnd);
		} catch (...) {
			// The rotation threw: the new elements are still live past the end and
			// the size does not cover them, so destroy them instead of leaking them.
			std::destroy(end(), newEnd);
			throw;
		}
		m_size += count;
		return mutPos;
	}

	template<std::input_iterator It>
	iterator insert(const_iterator pos, It first, It last)
	{
		assert(cbegin() <= pos && pos <= cend());
		const auto mutPos = begin() + (pos - cbegin());
		size_type inserted = 0;
		try {
			for (; first != last; ++first) {
				if (inserted == N - m_size) { throwLengthError(); }
				std::construct_at(end() + inserted, *first);
				++inserted;
			}
			std::rotate(mutPos, end(), end() + inserted);
		} catch (...) {
			std::destroy(end(), end() + inserted);
			throw;
		}
		m_size += inserted;
		return mutPos;
	}

	iterator insert(const_iterator pos, std::initializer_list<T> il) { return insert(pos, il.begin(), il.end()); }

	template<typename... Args>
	iterator emplace(const_iterator pos, Args&&... args)
	{
		assert(cbegin() <= pos && pos <= cend());
		const auto mutPos = begin() + (pos - cbegin());
		emplace_back(std::forward<Args>(args)...);
		std::rotate(mutPos, end() - 1, end());
		return mutPos;
	}

	iterator erase(const_iterator pos) { return erase(pos, pos + 1); }
	iterator erase(const_iterator first, const_iterator last)
	{
		assert(cbegin() <= first && first <= last && last <= cend());
		const auto mutFirst = begin() + (first - cbegin());
		const auto mutLast = begin() + (last - cbegin());
		if (mutFirst == mutLast) { return mutFirst; }
		const auto newEnd = std::move(mutLast, end(), mutFirst);
		std::destroy(newEnd, end());
		m_size = newEnd - begin();
		return mutFirst;
	}

	void push_back(const T& value) { emplace_back(value); }
	void push_back(T&& value) { emplace_back(std::move(value)); }

	template<typename... Args>
	reference emplace_back(Args&&... args)
	{
		checkAdditionalSize(1);
		const auto result = std::construct_at(end(), std::forward<Args>(args)...);
		++m_size;
		return *result;
	}

	void pop_back()
	{
		assert(!empty());
		--m_size;
		std::destroy_at(end());
	}

	void resize(size_type size)
	{
		if (size > N) { throw std::length_error{"size exceeds maximum size"}; }
		if (size < m_size) {
			std::destroy(begin() + size, end());
		} else {
			std::uninitialized_value_construct(end(), begin() + size);
		}
		m_size = size;
	}

	void resize(size_type size, const value_type& value)
	{
		if (size > N) { throw std::length_error{"size exceeds maximum size"}; }
		if (size < m_size) {
			std::destroy(begin() + size, end());
		} else {
			std::uninitialized_fill(end(), begin() + size, value);
		}
		m_size = size;
	}

	void swap(ArrayVector& other)
		noexcept(std::is_nothrow_swappable_v<T> && std::is_nothrow_move_constructible_v<T>)
	{
		using std::swap;
		swap(*this, other);
	}

	friend void swap(ArrayVector& a, ArrayVector& b)
		noexcept(std::is_nothrow_swappable_v<T> && std::is_nothrow_move_constructible_v<T>)
	{
		const auto toSwap = std::min(a.size(), b.size());
		const auto aSwapEnd = a.begin() + toSwap;
		const auto bSwapEnd = b.begin() + toSwap;
		std::swap_ranges(a.begin(), aSwapEnd, b.begin());
		std::uninitialized_move(aSwapEnd, a.end(), bSwapEnd);
		std::uninitialized_move(bSwapEnd, b.end(), aSwapEnd);
		std::destroy(aSwapEnd, a.end());
		std::destroy(bSwapEnd, b.end());
		std::swap(a.m_size, b.m_size);
	}

	friend constexpr auto operator<=>(const ArrayVector& l, const ArrayVector& r)
	{
		return std::lexicographical_compare_three_way(l.begin(), l.end(), r.begin(), r.end());
	}

	friend bool operator==(const ArrayVector& l, const ArrayVector& r)
	{
		return std::equal(l.begin(), l.end(), r.begin(), r.end());
	}

private:
	[[noreturn]] static void throwLengthError() { throw std::length_error{"size exceeds maximum size"}; }
	static void checkSize(size_type size) { if (size > N) { throwLengthError(); } }
	void checkAdditionalSize(size_type count) const
	{
		if (count > N - m_size) { throwLengthError(); }
	}

	alignas(T) std::byte m_data[std::max(N * sizeof(T), std::size_t{1})]; // Intentionally a raw array
	size_type m_size = 0;
};

} // namespace lmms

#endif // LMMS_ARRAY_VECTOR_H
