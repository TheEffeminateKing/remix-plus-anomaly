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

// Translator toolkit: one draw of each fixed-function fog state, for the fog replacement material the backend makes at
// the flush. Only the fog states of the frame being flushed are looked up, so at the bound the one used longest ago
// goes. A game whose fog changes all the time (weather) then costs one pass over the bounded table per new state,
// however many objects the scene holds.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <utility>

#include "../../util/xxHash/xxhash.h"

namespace dxvk {
  namespace translator {

    template<typename Draw, size_t kMaxDraws = 256>
    class FogDraws {
    public:
      // Whether a draw of the fog state is kept. Counts as a use of it in this frame.
      bool touch(XXH64_hash_t fog) {
        return find(fog) != nullptr;
      }

      // The kept draw of the fog state, or null. Counts as a use of it in this frame.
      const Draw* find(XXH64_hash_t fog) {
        const auto it = m_draws.find(fog);
        if (it == m_draws.end()) {
          return nullptr;
        }
        it->second.lastFrame = m_frame;
        return &it->second.draw;
      }

      // Keeps a draw of a fog state that has none. Returns false when the table is full of states used in this frame.
      bool add(XXH64_hash_t fog, Draw draw) {
        if (m_draws.size() >= kMaxDraws) {
          if (m_fullFrame == m_frame) {
            return false;
          }
          const auto oldest = std::min_element(m_draws.begin(), m_draws.end(), [](const auto& a, const auto& b) {
            return a.second.lastFrame < b.second.lastFrame;
          });
          if (oldest->second.lastFrame == m_frame) {
            m_fullFrame = m_frame;  // Nothing can go before the next frame, so its other draws need not look
            return false;
          }
          m_draws.erase(oldest);
        }
        m_draws.emplace(fog, Entry { std::move(draw), m_frame });
        return true;
      }

      void endFrame() {
        ++m_frame;
      }

      size_t size() const {
        return m_draws.size();
      }

    private:
      struct Entry {
        Draw draw;
        uint64_t lastFrame;
      };

      std::unordered_map<XXH64_hash_t, Entry> m_draws;
      uint64_t m_frame = 1;
      uint64_t m_fullFrame = 0;
    };

  } // namespace translator
} // namespace dxvk
