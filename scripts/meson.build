if stap.found()
  install_data('qemu-trace-stap', install_dir: get_option('bindir'))
endif

if get_option('whp_build_tests')
  test('xml-preprocess', files('xml-preprocess-test.py'), suite: ['unit'])
endif
