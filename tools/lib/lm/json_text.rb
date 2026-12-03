# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "json"

module LM
  # The one serializer for committed JSON (the profile tables, the source
  # lock, the opcode catalog): two-space indent, one member or element per
  # line, `[]` and `{}` when empty. It is written here so that committed
  # bytes do not depend on the json gem's pretty printer, which lays out
  # empty arrays and objects differently across versions. Scalars and
  # member names are written by JSON.generate.
  module JsonText
    module_function

    def call(value, indent = "")
      inner = "#{indent}  "
      case value
      in Hash if value.empty? then "{}"
      in Hash then "{\n#{value.map { |k, v| "#{inner}#{JSON.generate(k.to_s)}: #{call(v, inner)}" }.join(",\n")}\n#{indent}}"
      in Array if value.empty? then "[]"
      in Array then "[\n#{value.map { "#{inner}#{call(_1, inner)}" }.join(",\n")}\n#{indent}]"
      else JSON.generate(value)
      end
    end
  end
end
