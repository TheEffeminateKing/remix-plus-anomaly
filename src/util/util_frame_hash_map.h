/*
* Copyright (c) 2026, NVIDIA CORPORATION. All rights reserved.
*
* Permission is hereby granted, free of charge, to any person obtaining a
* copy of this software and associated documentation files (the "Software"),
* to deal in the Software without restriction, including without limitation
* the rights to use, copy, modify, merge, publish, distribute, sublicense,
* and/or sell copies of the Software, and to permit persons to whom the
* Software is furnished to do so, subject to the following conditions:
*
* The above copyright notice and this permission notice shall be included in
* all copies or substantial portions of the Software.
*
* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
* IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
* FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
* THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
* LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
* FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
* DEALINGS IN THE SOFTWARE.
*/
#pragma once

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include <xmmintrin.h>

#include "xxHash/xxhash.h"

namespace dxvk {

  // A map by hashes for data that is filled and dropped every frame. It keeps its memory: clear() takes constant time and
  // adding an entry allocates only while the table grows. The interface is the part of std::unordered_map its users need.
  // Adding an entry can move the others, so pointers and references to entries are valid only until the next one is added.
  template<typename T>
  class FrameHashMap {
  public:
    struct Entry {
      XXH64_hash_t first = 0;
      T second {};

    private:
      friend class FrameHashMap;
      uint32_t stamp = 0;    // the entry is part of the table while this equals the table's stamp
      bool erased = false;   // no longer in the map, but a search has to go on past it
    };

    static constexpr Entry* end() {
      return nullptr;
    }

    Entry* find(XXH64_hash_t key) {
      if (m_used == 0) {
        return nullptr;
      }
      for (size_t i = slotOf(key);; i = (i + 1) & (m_entries.size() - 1)) {
        Entry& entry = m_entries[i];
        if (entry.stamp != m_stamp) {
          return nullptr;
        }
        if (entry.first == key && !entry.erased) {
          return &entry;
        }
      }
    }

    // Loads the entry of a key that is looked up soon into the CPU's cache.
    void prefetch(XXH64_hash_t key) const {
      if (!m_entries.empty()) {
        _mm_prefetch(reinterpret_cast<const char*>(&m_entries[slotOf(key)]), _MM_HINT_T0);
      }
    }

    size_t count(XXH64_hash_t key) {
      return find(key) != nullptr ? 1 : 0;
    }

    size_t size() const {
      return m_size;
    }

    // Keeps the value of a key that is in the map already.
    std::pair<Entry*, bool> emplace(XXH64_hash_t key, T value) {
      if (Entry* pKnown = find(key)) {
        return { pKnown, false };
      }
      return { add(key, std::move(value)), true };
    }

    T& operator[](XXH64_hash_t key) {
      return emplace(key, T {}).first->second;
    }

    void erase(XXH64_hash_t key) {
      if (Entry* pEntry = find(key)) {
        pEntry->erased = true;
        --m_size;
      }
    }

    void clear() {
      m_used = 0;
      m_size = 0;
      if (++m_stamp == 0) {
        for (Entry& entry : m_entries) {
          entry.stamp = 0;
        }
        m_stamp = 1;
      }
    }

    void swap(FrameHashMap& other) {
      std::swap(m_entries, other.m_entries);
      std::swap(m_stamp, other.m_stamp);
      std::swap(m_used, other.m_used);
      std::swap(m_size, other.m_size);
    }

  private:
    size_t slotOf(XXH64_hash_t key) const {
      return size_t((key ^ (key >> 32)) * 0x9E3779B97F4A7C15ull >> 20) & (m_entries.size() - 1);
    }

    Entry* add(XXH64_hash_t key, T value) {
      if ((m_used + 1) * 2 > m_entries.size()) {
        grow();
      }
      size_t i = slotOf(key);
      while (m_entries[i].stamp == m_stamp) {
        i = (i + 1) & (m_entries.size() - 1);
      }
      Entry& entry = m_entries[i];
      entry.first = key;
      entry.second = std::move(value);
      entry.stamp = m_stamp;
      entry.erased = false;
      ++m_used;
      ++m_size;
      return &entry;
    }

    void grow() {
      std::vector<Entry> old = std::move(m_entries);
      const uint32_t oldStamp = m_stamp;
      m_entries = std::vector<Entry>(old.empty() ? 1024 : old.size() * 2);
      m_stamp = 1;
      m_used = 0;
      m_size = 0;
      for (Entry& entry : old) {
        if (entry.stamp == oldStamp && !entry.erased) {
          add(entry.first, std::move(entry.second));
        }
      }
    }

    std::vector<Entry> m_entries;   // a power of two, at most half of it used
    uint32_t m_stamp = 1;
    size_t m_used = 0;              // with erased entries
    size_t m_size = 0;
  };

} // namespace dxvk
