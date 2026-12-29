(header_delimiter) @punctuation.special

(divider) @punctuation.delimiter

(name) @markup.heading

(attribute_name) @attribute

((attribute
  name: (attribute_name) @_name
  parameter: (parameter) @module)
  (#eq? @_name ":language"))

((attribute
  name: (attribute_name) @_name
  parameter: (parameter) @constant.builtin)
  (#eq? @_name ":platform"))

(attribute
  [
    "("
    ")"
  ] @punctuation.bracket)

(preamble) @comment @spell
