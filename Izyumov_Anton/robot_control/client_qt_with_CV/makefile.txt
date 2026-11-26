TARGET   := client_qt
BUILD    := build
OBJ_DIR  := $(BUILD)/obj
MOC_DIR  := $(BUILD)/moc

SRC_DIR  := src
INC_DIR  := inc

CXX      := g++
CXXFLAGS := -std=c++17 -O2 -Wall -Wextra -fPIC -D_REENTRANT
CXXFLAGS += -I$(INC_DIR) -I$(MOC_DIR)

# --- Qt (5 или 6) ---
QT_PKG := $(shell pkg-config --exists Qt5Widgets && echo Qt5Widgets)
ifeq ($(QT_PKG),)
QT_PKG := $(shell pkg-config --exists Qt6Widgets && echo Qt6Widgets)
endif
ifeq ($(QT_PKG),)
$(error Не найден Qt5Widgets или Qt6Widgets. Установи qtbase5-dev или qt6-base-dev)
endif

QT_CFLAGS := $(shell pkg-config --cflags $(QT_PKG))
QT_LIBS   := $(shell pkg-config --libs   $(QT_PKG))

ifeq ($(QT_PKG),Qt5Widgets)
MOC := $(shell pkg-config --variable=host_bins   Qt5Core)/moc
else
MOC := $(shell pkg-config --variable=libexecdir  Qt6Core)/moc
endif
ifeq ($(wildcard $(MOC)),)
MOC := moc
endif

# --- GStreamer ---
GST_PKGS   := gstreamer-1.0 gstreamer-video-1.0 gstreamer-app-1.0
GST_CFLAGS := $(shell pkg-config --cflags $(GST_PKGS) 2>/dev/null)
GST_LIBS   := $(shell pkg-config --libs   $(GST_PKGS) 2>/dev/null)

ifeq ($(GST_CFLAGS),)
GST_CFLAGS := -I/usr/include/gstreamer-1.0 \
              -I/usr/include/glib-2.0 \
              -I/usr/lib/x86_64-linux-gnu/glib-2.0/include
endif
ifeq ($(GST_LIBS),)
GST_LIBS := -lgstreamer-1.0 -lgstapp-1.0 -lgstvideo-1.0 \
            -lgobject-2.0 -lglib-2.0
endif

# --- OpenCV ---
CV_CFLAGS := $(shell pkg-config --cflags opencv4 2>/dev/null)
ifeq ($(CV_CFLAGS),)
CV_CFLAGS := $(shell pkg-config --cflags opencv 2>/dev/null)
endif
CV_LIBS := $(shell pkg-config --libs opencv4 2>/dev/null)
ifeq ($(CV_LIBS),)
CV_LIBS := $(shell pkg-config --libs opencv 2>/dev/null)
endif

INCLUDES := $(QT_CFLAGS) $(GST_CFLAGS) $(CV_CFLAGS)
LDLIBS   := $(QT_LIBS)   $(GST_LIBS)   $(CV_LIBS) -lpthread

SRCS := $(wildcard $(SRC_DIR)/*.cpp)

MOC_HEADERS := $(shell grep -l "Q_OBJECT" $(INC_DIR)/*.h 2>/dev/null)
MOC_SRCS    := $(patsubst $(INC_DIR)/%.h,$(MOC_DIR)/moc_%.cpp,$(MOC_HEADERS))
MOC_OBJS    := $(MOC_SRCS:.cpp=.o)

OBJS     := $(patsubst $(SRC_DIR)/%.cpp,$(OBJ_DIR)/%.o,$(SRCS))
ALL_OBJS := $(OBJS) $(MOC_OBJS)
DEPS     := $(ALL_OBJS:.o=.d)

.PHONY: all clean run info

all: info $(TARGET)

$(TARGET): $(ALL_OBJS)
	$(CXX) $(CXXFLAGS) $(INCLUDES) -o $@ $^ $(LDLIBS)

$(OBJ_DIR)/%.o: $(SRC_DIR)/%.cpp | $(OBJ_DIR)
	$(CXX) $(CXXFLAGS) $(INCLUDES) -MMD -MP -c $< -o $@

$(MOC_DIR)/moc_%.cpp: $(INC_DIR)/%.h | $(MOC_DIR)
	$(MOC) $(QT_CFLAGS) $< -o $@

$(MOC_DIR)/moc_%.o: $(MOC_DIR)/moc_%.cpp | $(MOC_DIR)
	$(CXX) $(CXXFLAGS) $(INCLUDES) -MMD -MP -c $< -o $@

$(OBJ_DIR):
	@mkdir -p $(OBJ_DIR)

$(MOC_DIR):
	@mkdir -p $(MOC_DIR)

.PRECIOUS: $(MOC_SRCS)

-include $(DEPS)

info:
	@echo "== Client build info =="
	@echo "TARGET    : $(TARGET)"
	@echo "QT_PKG    : $(QT_PKG)"
	@echo "MOC       : $(MOC)"
	@echo "SRCS      : $(SRCS)"
	@echo "MOC_HEADS : $(MOC_HEADERS)"
	@echo "================"

run: all
	./$(TARGET)

clean:
	@rm -rf $(BUILD) $(TARGET)
	@echo "Cleaned."
