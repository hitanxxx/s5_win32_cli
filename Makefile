CC 		= gcc
CXX 	= cxx
LD 		= ld
STRIP	= strip 
WINDRES	= windres

# inc dir 
INCDIR += -I./inc
INCDIR += -I./openssl_lib/include 

# src dir 
SRCDIR += ./src


CSRCS += $(foreach d, $(SRCDIR), $(wildcard $d/*.c))
CSRCS += $(foreach d, $(SRCDIR), $(wildcard $d/*.cpp))
COBJS += $(patsubst %.c,%.o,$(patsubst %.cpp,%.o,$(CSRCS)))


LDFLAGS += -lws2_32 -lcrypt32 -lbcrypt -lgdi32 -ladvapi32 -luser32


DEPLIBS +=  ./openssl_lib/lib64/libssl.a \
			./openssl_lib/lib64/libcrypto.a


CFLAGS += -Wall -ffunction-sections -fdata-sections
CFLAGS += -O0
CFLAGS += -fstrict-aliasing -march=x86-64 -mtune=generic -pipe
CFLAGS += $(INCDIR)

.c.o:
	@echo "> $<"
	@$(CC) -c $(CFLAGS)  -o $@ $<
.cpp.o:
	@echo "> $<"
	@$(CXX) -c $(CFLAGS)  -o $@ $<


all: s5 s5ui

s5: $(COBJS)
	@echo "[CC]:($(CC))"
	$(CC) -o $@ $(COBJS) $(DEPLIBS) $(LDFLAGS) -Wl,--gc-sections
	$(STRIP) $@.exe
	@md5sum $@
	@echo "===== s5 generate ====="
	
s5ui: s5_ui.c src/cJSON.c s5_ui_res.o
	$(CC) -O2 -mwindows -o $@ s5_ui.c src/cJSON.c s5_ui_res.o -Iinc \
		-luser32 -lgdi32 -lcomctl32 -liphlpapi -ladvapi32 -lole32 -lws2_32 \
		-static -static-libgcc
	$(STRIP) $@.exe
	@echo "===== s5ui generate ====="
	cp -rf s5 s5ui release
	cp -rf cfg.json release
	@echo "===== release generate ====="

# manifest + icon + version info; windres ships with MSYS2 (ucrt64/bin)
s5_ui_res.o: s5_ui.rc s5_ui.manifest s5_ui.ico
	$(WINDRES) -I. -o $@ s5_ui.rc

clean:
	$(RM) s5 s5ui
	$(RM) $(COBJS) s5_ui_res.o
	$(RM) release/*


