/**
 * @file Corpus test files for tree-sitter grammars (`test/corpus/*`)
 * @license MIT
 */

/// <reference types="tree-sitter-cli/dsl" />
// @ts-check

export default grammar({
  name: 'test',

  externals: $ => [
    $._header_open,
    $._header_close,
    $._name_line,
    $.attribute_name,
    $._preamble_line,
    $._input_line,
    $.divider,
    $._output_line,
    $._error_sentinel,
  ],

  rules: {
    file: $ => seq(optional($.preamble), repeat($.test)),

    // Text before the first test, which the CLI skips.
    preamble: $ => repeat1($._preamble_line),

    test: $ => seq(
      $.header,
      optional($.input),
      $.divider,
      optional($.output),
    ),

    // Name and attribute lines may come in any order. The CLI's test name is the lines before the
    // first attribute.
    header: $ => seq(
      alias($._header_open, $.header_delimiter),
      repeat(choice($.name, $.attribute)),
      alias($._header_close, $.header_delimiter),
    ),

    name: $ => prec.right(repeat1($._name_line)),

    // Any name that starts with ':'. The parameter runs to the line's last character that is not
    // whitespace or ')'.
    attribute: $ => seq(
      field('name', $.attribute_name),
      optional(seq(
        token.immediate('('),
        optional(field('parameter', alias(
          /[^\s)]([^\r\n]*[^\s)])?/,
          $.parameter,
        ))),
        // zero or more to aid error recovery and handle trailing ')'s
        repeat(')'),
      )),
    ),

    // The lines before the divider, excluding the final newline and any trailing whitespace on
    // the last line.
    input: $ => repeat1($._input_line),

    // From the first to the last non-blank line after the divider.
    output: $ => repeat1($._output_line),
  },
});
