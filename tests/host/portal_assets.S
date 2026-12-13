/* Minimal embedded assets exercise streaming boundaries without a Node build. */
.section .rodata
.global _binary_portal_prefix_html_start, _binary_portal_prefix_html_end
_binary_portal_prefix_html_start:
.ascii "<html data-theme=\""
_binary_portal_prefix_html_end:
.global _binary_portal_middle_html_start, _binary_portal_middle_html_end
_binary_portal_middle_html_start:
.ascii "\"><script type=\"application/json\">"
_binary_portal_middle_html_end:
.global _binary_portal_suffix_html_start, _binary_portal_suffix_html_end
_binary_portal_suffix_html_start:
.ascii "</script></html>"
_binary_portal_suffix_html_end:
.global _binary_app_js_gz_start, _binary_app_js_gz_end
_binary_app_js_gz_start:
.byte 0x1f, 0x8b, 0x08, 0x00
_binary_app_js_gz_end:
.global _binary_app_css_gz_start, _binary_app_css_gz_end
_binary_app_css_gz_start:
.byte 0x1f, 0x8b, 0x08, 0x01
_binary_app_css_gz_end:
.section .note.GNU-stack,"",@progbits
