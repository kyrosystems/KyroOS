# Use musl's own arch selection and compile options for its standalone math
# routines. The ASCII floating-point parser uses only a private string stream.
include Makefile
MATH_OBJECTS := $(filter obj/src/math/%,$(LIBC_OBJS)) $(addprefix obj/src/,\
	stdlib/abs.o stdlib/atof.o stdlib/strtod.o internal/floatscan.o internal/shgetc.o \
	stdio/__uflow.o stdio/__toread.o misc/ffs.o ctype/isspace.o)
lib/kyromath.a: $(MATH_OBJECTS)
	$(AR) rcs $@ $^
