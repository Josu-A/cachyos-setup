;; extends

; Inline MDX components such as <TextModal image="...">, highlighted as HTML.
((html_tag) @injection.content
  (#set! injection.language "html"))
