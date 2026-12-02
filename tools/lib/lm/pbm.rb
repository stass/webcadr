# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "zlib"
require_relative "error"

module LM
  # Plain (P1) PBM screenshots, as usim writes them, and their conversion to
  # an 8-bit grayscale PNG. Comments in the PBM header are not supported
  # (usim writes none).
  module Pbm
    class Error < LM::Error; end

    # Larger than any CADR screen (768x963); bounds memory for a bad header.
    MAX_SIDE = 4096
    # A full-size image with a separator after every pixel, plus the header.
    MAX_FILE = (MAX_SIDE**2 * 2) + 64

    Image = Data.define(:width, :height, :rows)

    module_function

    # Parses binary PBM text into rows of "0"/"1" characters, 1 being black.
    def parse(text)
      magic, width, height, bits = text.b.split(/\s+/, 4)
      raise Error, "not a plain PBM (P1) file" unless magic == "P1"
      raise Error, "bad size field" unless [width, height].all? { /\A[0-9]+\z/.match?(_1.to_s) }

      width, height = [width, height].map { Integer(_1, 10) }
      raise Error, "bad size #{width}x#{height}" unless [width, height].all? { (1..MAX_SIDE).cover?(_1) }

      pixels = bits.to_s.delete("^01")
      raise Error, "expected #{width * height} pixels, found #{pixels.size}" unless pixels.size == width * height

      Image.new(width:, height:, rows: pixels.scan(/.{#{width}}/))
    end

    def read(path)
      raise Error, "#{path} is larger than #{MAX_FILE} bytes" if File.size(path) > MAX_FILE

      parse(File.binread(path))
    end

    # Each PNG row starts with filter type 0; black is 0, white 255.
    def png(image)
      scanlines = image.rows.map { "\0".b + _1.tr("01", "\xff\x00".b).b }.join
      "\x89PNG\r\n\x1a\n".b +
        chunk("IHDR", [image.width, image.height, 8, 0, 0, 0, 0].pack("NNC5")) +
        chunk("IDAT", Zlib.deflate(scanlines)) +
        chunk("IEND", "".b)
    end

    private_class_method def chunk(type, body) =
      [body.bytesize].pack("N") + type.b + body + [Zlib.crc32(type + body)].pack("N")
  end
end
