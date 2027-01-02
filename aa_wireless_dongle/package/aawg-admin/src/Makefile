CXXFLAGS ?= -O2

aawg-admin: $(wildcard *.cpp) $(wildcard *.h)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -std=c++17 -Wall -Wextra -Werror $(filter %.cpp,$^) $(LDFLAGS) -lssl -lcrypto -lpthread -o $@

.PHONY: clean
clean:
	rm -f aawg-admin
