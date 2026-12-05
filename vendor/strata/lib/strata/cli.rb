# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "../strata"

module Strata
  # The strata command (docs/design.md section 10.1): builds a program
  # from rules files and a database from facts files, checks it, and
  # prints its findings, or else the answers of queries on its model or a
  # dump of its rows, and with -v what the check counted on standard
  # error. run takes the arguments and the two output streams
  # and returns the exit status, so nothing here exits the process. It
  # reads only the files it is named; queries and binding values go
  # through the parser, never Ruby.
  module CLI
    CLEAN = 0
    FINDINGS = 1
    FAILED = 2

    USAGE = "Usage: strata [options] RULES.dl... [--facts FACTS.dl]..."
    FORMATS = %i[text tsv].freeze
    TSV_ESCAPES = { "\\" => "\\\\", "\t" => "\\t", "\n" => "\\n", "\r" => "\\r" }.freeze

    # One option of the command: its spellings, the name of its value
    # (nil for one that takes none), whether it may be given more than
    # once, and its line of help. The table is every option there is; the
    # help text is written from it.
    Option = Data.define(:short, :long, :value, :repeatable, :help)
    OPTIONS = [
      Option.new(short: "-f", long: "--facts", value: "FILE", repeatable: true, help: "a facts source"),
      Option.new(short: "-q", long: "--query", value: "TEXT", repeatable: true, help: "answer a query on the model"),
      Option.new(short: "-b", long: "--bind", value: "NAME=VALUE", repeatable: true,
                 help: "bind a variable of the query before it"),
      Option.new(short: nil, long: "--format", value: "FORMAT", repeatable: false,
                 help: "write answers as text (the default) or tsv"),
      Option.new(short: "-d", long: "--dump", value: "RELATION", repeatable: true,
                 help: "write a relation's rows as facts"),
      Option.new(short: "-E", long: "--dump-all", value: nil, repeatable: false, help: "write every relation's rows as facts"),
      Option.new(short: nil, long: "--rows", value: "N", repeatable: false, help: "the most rows the rules may derive"),
      Option.new(short: nil, long: "--steps", value: "N", repeatable: false, help: "the most steps the check may take"),
      Option.new(short: "-v", long: "--verbose", value: nil, repeatable: true,
                 help: "print check statistics to stderr; -vv in detail"),
      Option.new(short: "-h", long: "--help", value: nil, repeatable: false, help: "print this text and exit"),
      Option.new(short: "-V", long: "--version", value: nil, repeatable: false, help: "print the version and exit")
    ].freeze
    # Every spelling of every option, and -vv, the one grouping read: -v
    # given twice.
    SPELLINGS = OPTIONS.flat_map { |option| [option.short, option.long].compact.map { [_1, option] } }.to_h
                       .then { _1.merge("-vv" => _1.fetch("-v")) }.freeze
    HELP = OPTIONS.map { |option|
      short = option.short && "#{option.short},"
      spelled = [option.long, option.value].compact.join(" ")
      format("  %-4s%-21s%s%s\n", short, spelled, option.help, (" (repeatable)" if option.repeatable && option.value))
    }.join.then { "#{USAGE}\n#{_1}" }.freeze

    # The command line, read: the rules and facts files in order; the
    # queries in order, each a Request; the format of their answers; the
    # relations to dump, an Array of names, :all, or nil for no dump; the
    # limits given, a Hash for Limits.new; and how many times -v is given,
    # 0 to 2.
    Options = Data.define(:rules, :facts, :queries, :format, :dump, :limits, :verbosity)

    # One query: its text and its bindings, a Hash from Symbol to value.
    Request = Data.define(:text, :bindings)

    # A command line the command cannot run; its message follows
    # "strata: " on standard error. It never leaves run.
    class UsageError < Error; end
    private_constant :UsageError

    module_function

    def run(argv, stdout:, stderr:)
      case parse_arguments(argv)
      in String => text
        stdout.write(text)
        CLEAN
      in Options => options then check(options, stdout:, stderr:)
      end
    rescue UsageError => e
      stderr.write("strata: #{e.message}\n#{USAGE}\n")
      FAILED
    rescue Error => e
      stderr.write("#{e.message}\n")
      FAILED
    end

    # The Options of a command line, or the text --help or --version
    # asks for once the whole line is read (section 10.1). Each argument
    # is read as bytes, so a query or binding that is not UTF-8 reaches
    # R1's source checks. An option is spelled whole; a long one takes its
    # value after "=" or as the next argument, a short one as the next
    # argument. "--" makes every later argument a rules source, and so
    # does "-" or any argument not starting with "-". A --bind belongs to
    # the --query before it.
    def parse_arguments(argv)
      rules = []
      facts = []
      queries = [] # each a query's text and its binding texts
      dumped = []
      limits = {}
      dump_all = false
      verbosity = 0
      answer_format = nil
      shown = nil
      seen = {}
      rest = argv.map(&:b)
      until rest.empty?
        arg = rest.shift
        if arg == "--"
          rules.concat(rest)
          break
        end
        next rules << arg if arg == "-" || !arg.start_with?("-")

        name, attached = arg.start_with?("--") ? arg.split("=", 2) : [arg, nil]
        option = SPELLINGS.fetch(name) { raise UsageError, "invalid option: #{arg}" }
        raise UsageError, "#{option.long} is given twice" if seen[option] && !option.repeatable
        raise UsageError, "#{name} takes no argument" if option.value.nil? && attached

        seen[option] = true
        if option.value
          value = attached || rest.shift
          raise UsageError, "missing argument: #{name}" if value.nil?
        end
        case option.long
        in "--help" then shown ||= HELP
        in "--version" then shown ||= "strata #{VERSION}\n"
        in "--facts" then facts << value
        in "--query" then queries << [value, []]
        in "--bind"
          raise UsageError, "--bind needs a --query before it" if queries.empty?

          _text, bindings = queries.last
          bindings << value
        in "--format" then answer_format = FORMATS.find { _1.to_s == value } || raise(UsageError, "invalid argument: --format #{value}")
        in "--dump" then dumped << value.to_sym
        in "--dump-all" then dump_all = true
        in "--rows" then limits[:rows] = decimal(name, value)
        in "--steps" then limits[:steps] = decimal(name, value)
        in "--verbose"
          verbosity += name == "-vv" ? 2 : 1
          raise UsageError, "--verbose is given more than twice" if verbosity > 2
        end
      end
      shown || checked_options(rules:, facts:, queries:, dumped:, dump_all:, format: answer_format, limits:, verbosity:)
    end

    def decimal(name, text)
      raise UsageError, "invalid argument: #{name} #{text}" unless text.match?(/\A[0-9]+\z/)

      Integer(text, 10)
    end

    def checked_options(rules:, facts:, queries:, dumped:, dump_all:, format:, limits:, verbosity:)
      raise UsageError, "no rules source is given" if rules.empty?
      raise UsageError, "--dump and --dump-all are given together" if dump_all && !dumped.empty?

      dump = if dump_all then :all
             elsif !dumped.empty? then dumped.uniq
             end
      raise UsageError, "--format needs --query" if format && queries.empty?
      raise UsageError, "a dump is not given together with a query" if dump && !queries.empty?

      requests = queries.map { |text, bindings| Request.new(text:, bindings: read_bindings(bindings)) }
      Options.new(rules:, facts:, queries: requests, format: format || :text, dump:, limits:, verbosity:)
    end

    # Each NAME=VALUE as a name and its value, one constant read by the
    # parser from a source named "(bind NAME)" (R6 to R8).
    def read_bindings(texts)
      texts.each_with_object({}) do |text, bindings|
        name, value = text.split("=", 2)
        raise UsageError, "--bind wants NAME=VALUE, not #{text}" if value.nil? || name.empty?
        raise UsageError, "#{name} is bound twice" if bindings.key?(name.to_sym)

        bindings[name.to_sym] = Strata.parse(value, role: :constant, name: "(bind #{name})").first.value
      end
    end

    # Checks the database of the options' files under their limits,
    # prints its statistics as -v asks, and prints its findings, or else
    # what the options ask of its model. check! does not check again: a
    # database keeps the result of each Limits value it was checked under.
    def check(options, stdout:, stderr:)
      limits = Limits.new(**options.limits)
      program = Strata.program(files: options.rules)
      database = program.database(files: options.facts)
      report = database.check(limits:)
      stderr.write(statistics(report.stats, verbosity: options.verbosity))
      unless report.findings.empty?
        stdout.write(report.to_s)
        return FINDINGS
      end

      model = database.check!(limits:)
      stdout.write(output(options, program:, model:))
      CLEAN
    end

    # The lines -v writes, the totals, and those -vv adds, one for each
    # node and then each constraint (section 10.1); none without -v.
    def statistics(stats, verbosity:)
      return "" if verbosity.zero?

      totals = [count(stats.stated, "stated row"), count(stats.rows, "derived row"), count(stats.steps, "step")].join(", ")
      units = verbosity < 2 ? [] : [*stats.nodes, *stats.constraints].map { unit_line(_1) }
      [totals, *units].map { "strata: #{_1}\n" }.join
    end

    # A node's or constraint's line; one not evaluated says how it was not.
    def unit_line(unit)
      counts = case unit
               in Stats::Node[relations:, rows:, steps:]
                 "node #{relations.join(', ')}: #{count(rows, 'derived row')}, #{count(steps, 'step')}"
               in Stats::Constraint[label:, steps:] then "constraint #{label}: #{count(steps, 'step')}"
               end
      unit.status == :evaluated ? counts : "#{counts}, #{unit.status}"
    end

    def count(number, noun) = "#{number} #{noun}#{'s' unless number == 1}"

    # The answers of every query, or the dump, as one text, so a query
    # that raises leaves nothing written.
    def output(options, program:, model:)
      case options.dump
      in nil then options.queries.map { answers(model, _1, format: options.format) }.join("\n")
      in :all then dump(model, program.relations.keys)
      in Array => names then dump(model, names)
      end
    end

    def dump(model, names) = Strata.dump(names.flat_map { model.rows(_1).to_a })

    # A query's answers as a block of lines in a format (section 10.1).
    def answers(model, request, format:)
      found = model.query(request.text, **request.bindings)
      case format
      in :text then found.map { "#{answer_text(_1)}\n" }.join
      in :tsv then [members(request), *found.map { _1.to_h.values }].map { |cells| tsv_line(cells) }.join
      end
    end

    # An answer as its members written as a fact's columns are, an
    # integer in decimal, made printable as a report is (R53).
    def answer_text(answer)
      pairs = answer.to_h.map { |name, value| "#{name}: #{Syntax.literal(value)}" }
      Strata.printable("(#{pairs.join(', ')})")
    end

    # The names of a query's answer members, which the TSV header needs
    # even when the query has no answer to take them from.
    def members(request) =
      Query.answer_names(Strata.parse(request.text, role: :query, name: Query::SOURCE).first, request.bindings)

    def tsv_line(cells) = "#{cells.map { tsv_cell(_1) }.join("\t")}\n"

    # A TSV cell: an integer in decimal, a symbol's name or a string's
    # characters, with backslash, tab, line feed and carriage return
    # escaped.
    def tsv_cell(value) = value.is_a?(Integer) ? value.to_s : value.to_s.gsub(/[\\\t\n\r]/, TSV_ESCAPES)

    private_class_method :parse_arguments, :decimal, :checked_options, :read_bindings, :check, :statistics, :unit_line,
                         :count, :output, :dump, :answers, :answer_text, :members, :tsv_line, :tsv_cell
  end
end
