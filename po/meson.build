i18n = import('i18n')

gettext_tools_found = true
foreach tool : ['xgettext', 'msgfmt']
  if not find_program(tool, required: get_option('gettext')).found()
    gettext_tools_found = false
  endif
endforeach

if gettext_tools_found
  i18n.gettext(meson.project_name(),
               args: '--msgid-bugs-address=qemu-devel@nongnu.org',
               preset: 'glib')
endif
