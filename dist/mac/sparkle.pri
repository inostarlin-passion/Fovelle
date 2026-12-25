# Provision the pinned official distribution with CMake once, or set FOVELLE_SPARKLE_ROOT.
FOVELLE_REPO_ROOT = $$clean_path($$PWD/../..)
SPARKLE_ROOT = $$(FOVELLE_SPARKLE_ROOT)
isEmpty(SPARKLE_ROOT): SPARKLE_ROOT = $$FOVELLE_REPO_ROOT/build/_deps/sparkle
!exists($$SPARKLE_ROOT/Sparkle.framework): error("Provision Sparkle with CMake first or set FOVELLE_SPARKLE_ROOT")
LIBS += -F$$shell_quote($$SPARKLE_ROOT) -framework Sparkle
QMAKE_LFLAGS += -Wl,-rpath,$$shell_quote($$SPARKLE_ROOT)
SPARKLE_SOURCE = $$FOVELLE_REPO_ROOT/src/updatechecker_sparkle.mm
sparkle_compile.input = SPARKLE_SOURCE
sparkle_compile.output = $$OBJECTS_DIR/updatechecker_sparkle.o
sparkle_compile.commands = $$QMAKE_CXX -c -x objective-c++ -fobjc-arc $(CXXFLAGS) $(INCPATH) -F$$shell_quote($$SPARKLE_ROOT) ${QMAKE_FILE_IN} -o ${QMAKE_FILE_OUT}
sparkle_compile.variable_out = OBJECTS
sparkle_compile.CONFIG += target_predeps
QMAKE_EXTRA_COMPILERS += sparkle_compile
