# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

module Strata
  # Values an immutable object derives from itself on first use and keeps
  # (docs/design.md section 8): a database's check results, a model's
  # sorted rows. fetch computes a key's value outside the lock, so two
  # threads asking together may both compute it; the first value stored
  # is the one every fetch returns from then on, and a value is stored only
  # once it is complete. A computation that raises stores nothing.
  class Memo
    def initialize
      @values = {}
      @lock = Mutex.new
      freeze
    end

    def fetch(key)
      @lock.synchronize { return @values[key] if @values.key?(key) }
      value = yield
      @lock.synchronize { @values.fetch(key) { @values[key] = value } }
    end

    # The values stored so far, by key.
    def to_h = @lock.synchronize { @values.dup }

    def inspect = "#<#{self.class}>"
  end
end
