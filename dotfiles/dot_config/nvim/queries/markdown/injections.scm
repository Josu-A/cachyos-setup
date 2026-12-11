;; extends

; MDX import lines, highlighted as TypeScript.
((paragraph) @injection.content
  (#lua-match? @injection.content "^import ")
  (#set! injection.language "tsx")
  (#set! injection.include-children))
