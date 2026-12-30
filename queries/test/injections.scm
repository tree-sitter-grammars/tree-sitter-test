((test
  (header
    (attribute
      name: (attribute_name) @_name
      parameter: (parameter) @injection.language))
  (input) @injection.content)
  (#eq? @_name ":language"))

((output) @injection.content
  (#match? @injection.content "^[0-9]")
  (#set! injection.language "cst"))

((output) @injection.content
  (#not-match? @injection.content "^[0-9]")
  (#set! injection.language "tssexp"))
