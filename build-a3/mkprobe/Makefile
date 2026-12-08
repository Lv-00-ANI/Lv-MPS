SHELL := sh

# d: exact structure of negative recipe, ASCII only
d:
	@fail=0; \
	for t in tests/*.c; do \
	  [ -e "$$t" ] || continue; \
	  echo "[negative] $$t"; \
	  if false; then \
	    echo "  FAIL: $$t should-fail-but-passed"; fail=1; \
	  else echo "  OK: $$t failed-as-expected"; fi; \
	done; \
	exit $$fail

# e: for + if, Chinese echo, no $t in the Chinese line
e:
	@fail=0; \
	for t in tests/*.c; do \
	  echo "[negative] $$t"; \
	  if false; then \
	    echo "  FAIL: 应当失败但通过了"; fail=1; \
	  else echo "  OK: 如期失败"; fi; \
	done; \
	exit $$fail

# f: no loop, if + Chinese echo with $t
f:
	@if false; then \
	  echo "  FAIL: $$t 应当失败但通过了"; \
	else echo "  OK"; fi

# g: for loop, no if, Chinese echo with $t
g:
	@for t in tests/*.c; do \
	  echo "  FAIL: $$t 应当失败但通过了"; \
	done
