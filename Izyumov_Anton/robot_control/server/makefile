TARGET   := server
BUILD    := build
OBJ_DIR  := $(BUILD)/obj

SRC_DIR  := src
INC_DIR  := inc

CXX      := g++
CXXFLAGS := -std=c++17 -O2 -Wall -Wextra -fPIC -D_REENTRANT
CXXFLAGS += -I$(INC_DIR)

# --- Архитектура ---
# uname -m: x86_64 на PC, aarch64 на Raspberry Pi.
ARCH := $(shell uname -m)
ifeq ($(ARCH),aarch64)
MULTIARCH := aarch64-linux-gnu
else
MULTIARCH := x86_64-linux-gnu
endif

# --- GStreamer ---
GST_CFLAGS := $(shell pkg-config --cflags gstreamer-1.0 gstreamer-app-1.0 gstreamer-video-1.0 2>/dev/null)
GST_LIBS   := $(shell pkg-config --libs   gstreamer-1.0 gstreamer-app-1.0 gstreamer-video-1.0 2>/dev/null)

# Fallback, если pkg-config не смог (например, из-за отсутствия libunwind.pc).
ifeq ($(GST_CFLAGS),)
GST_CFLAGS := -I/usr/include/gstreamer-1.0 \
              -I/usr/include/$(MULTIARCH)/gstreamer-1.0 \
              -I/usr/include/glib-2.0 \
              -I/usr/lib/$(MULTIARCH)/glib-2.0/include
endif
ifeq ($(GST_LIBS),)
GST_LIBS := -lgstreamer-1.0 -lgstapp-1.0 -lgstbase-1.0 -lgstvideo-1.0 \
            -lgobject-2.0 -lglib-2.0
endif

# --- Исходники и объекты ---
SRCS := $(wildcard $(SRC_DIR)/*.cpp)
OBJS := $(patsubst $(SRC_DIR)/%.cpp,$(OBJ_DIR)/%.o,$(SRCS))
DEPS := $(OBJS:.o=.d)

INCLUDES := $(GST_CFLAGS)
LDLIBS   := $(GST_LIBS) -lpthread

.PHONY: all clean run info

all: info $(TARGET)

$(TARGET): $(OBJS)
	$(CXX) $(CXXFLAGS) $(INCLUDES) -o $@ $^ $(LDLIBS)

$(OBJ_DIR)/%.o: $(SRC_DIR)/%.cpp | $(OBJ_DIR)
	$(CXX) $(CXXFLAGS) $(INCLUDES) -MMD -MP -c $< -o $@

$(OBJ_DIR):
	@mkdir -p $(OBJ_DIR)

-include $(DEPS)

info:
	@echo "== Build info =="
	@echo "ARCH     : $(ARCH)"
	@echo "MULTIARCH: $(MULTIARCH)"
	@echo "TARGET   : $(TARGET)"
	@echo "SRC_DIR  : $(SRC_DIR)"
	@echo "INC_DIR  : $(INC_DIR)"
	@echo "OBJ_DIR  : $(OBJ_DIR)"
	@echo "SRCS     : $(SRCS)"
	@echo "OBJS     : $(OBJS)"
	@echo "CXX      : $(CXX)"
	@echo "CXXFLAGS : $(CXXFLAGS)"
	@echo "GST_CFLAGS: $(GST_CFLAGS)"
	@echo "GST_LIBS  : $(GST_LIBS)"
	@echo "================"

run: all
	./$(TARGET)

clean:
	@rm -rf $(BUILD) $(TARGET)
	@echo "Cleaned."