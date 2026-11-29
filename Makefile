CXX      := clang++
CXXFLAGS := -std=c++20 -Wall -Wextra -Wpedantic
DEBUG    := -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
RELEASE  := -O3 -DNDEBUG

TARGET   := cvm
TEST_BIN := cvm_tests

.PHONY: all release test clean

all:
	$(CXX) $(CXXFLAGS) $(DEBUG) src/main.cpp -o $(TARGET)

release:
	$(CXX) $(CXXFLAGS) $(RELEASE) src/main.cpp -o $(TARGET)

test:
	$(CXX) $(CXXFLAGS) $(DEBUG) tests/test_cvm.cpp -o $(TEST_BIN)
	./$(TEST_BIN)

clean:
	rm -rf $(TARGET) $(TARGET).dSYM $(TEST_BIN) $(TEST_BIN).dSYM build
