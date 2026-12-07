CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Werror -pedantic
ZMQ_LIBS ?= -l:libzmq.so.5
PYTHON ?= python3

BUILD_DIR := build
BINARIES := $(BUILD_DIR)/controller $(BUILD_DIR)/worker
OBJECTS := $(BUILD_DIR)/controller.o $(BUILD_DIR)/worker.o $(BUILD_DIR)/transport.o

.PHONY: all clean test trace report
all: $(BINARIES)

$(BUILD_DIR):
	mkdir -p $@

$(BUILD_DIR)/%.o: src/%.cpp | $(BUILD_DIR)
	$(CXX) $(CPPFLAGS) -isystem vendor/libzmq $(CXXFLAGS) -pthread -MMD -MP -c $< -o $@

$(BINARIES): %: %.o $(BUILD_DIR)/transport.o
	$(CXX) $(LDFLAGS) -pthread -o $@ $^ $(ZMQ_LIBS) $(LDLIBS)

-include $(OBJECTS:.o=.d)

test: all
	$(PYTHON) tests/integration.py

trace: all
	$(PYTHON) tests/integration.py --record report

report:
	$(MAKE) -C report

clean:
	rm -rf $(BUILD_DIR)
