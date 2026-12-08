SHELL := C:/msys64/usr/bin/sh.exe
x:
	@fail=0; \
	for t in a b; do \
	  if false; then \
	    echo "  FAIL: $$t 应当失败但通过了"; fail=1; \
	  else echo "  OK: $$t 如期失败"; fi; \
	done; \
	exit $$fail
