# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

module LM
  # The check every reader applies to a byte field a profile table supplies
  # (a bit position and a size) before it shifts or masks with it: the field
  # lies inside a 32-bit word. A table is input, so without the check a
  # malformed entry could make a shift or mask of unbounded width.
  module BitField
    WORD_BITS = 32

    module_function

    def valid?(position, size) =
      [position, size].all?(Integer) && !position.negative? && size.positive? && position + size <= WORD_BITS
  end
end
