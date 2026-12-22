# The JIT compiling and running guest code, linked with the core's objects:
#   make -f Makefile -f tools/tests/jit_smoke.mk check-jit
# with the variables the core was built with. Kept out of the Makefile, which
# every object depends on.
JIT_SMOKE := $(BUILD_DIR)/tests/jit-smoke
$(JIT_SMOKE): tools/tests/jit_smoke_test.cc $(BUILD_DIR)/$(TARGET)
	@mkdir -p "$(@D)"
	$(CXX) $(BASE_FLAGS) $(CPPFLAGS) $(CXXFLAGS) tools/tests/jit_smoke_test.cc -o "$@" @$(BUILD_DIR)/objects.rsp $(filter -flto% -fuse-ld%,$(LDFLAGS)) $(LDLIBS)
.PHONY: check-jit
check-jit: $(JIT_SMOKE)
	"$(JIT_SMOKE)"
