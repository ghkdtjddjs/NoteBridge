CC ?= cc
CFLAGS ?= -O2 -g
CPPFLAGS += -Isrc
WARN = -pthread -std=c11 -Wall -Wextra -Wpedantic
CORE = src/probe.c src/pdf.c
IMAGE_MATCH = src/image_match.c src/image_match.h
MU_CFLAGS := $(shell pkg-config --cflags mupdf)
MU_LIBS := $(shell pkg-config --static --libs mupdf) $(shell pkg-config --libs harfbuzz)
CAIRO := $(shell pkg-config --libs cairo)
GTK := $(shell pkg-config --cflags --libs gtk+-3.0)

all: build/notebridge
build/notebridge: src/page_review.c src/page_review.h
build/notebridge build/test-background build/test-session build/test-translation build/test-local build/test-visual build/test-compare build/test-image-pdf: $(IMAGE_MATCH)
build/test-image-match: tests/test_image_match.c $(IMAGE_MATCH) | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $(filter %.c,$^) -o $@ $(LDFLAGS) -lm
build:
	mkdir -p $@
build/notebridge: src/background.c src/background.h src/work.c src/work.h src/local_match.c src/local_match.h src/compare.c src/compare.h src/compare_gui.c src/compare_gui.h src/study_gui.c src/study_gui.h src/study.c src/study_cli.c src/study.h src/pdf_text.c src/pdf_text.h src/gui.c src/gui.h src/session.h src/main.c src/review.c src/mupdf_io.c src/visual_review.c src/review_log.c $(CORE) src/review_log.h src/visual_review.h src/probe.h src/mupdf_io.h | build
	$(CC) $(CPPFLAGS) $(MU_CFLAGS) $(CFLAGS) $(WARN) $(filter %.c,$^) -o $@ $(LDFLAGS) $(MU_LIBS) $(CAIRO) $(shell pkg-config --libs lept) $(GTK)
build/fixtures: tests/fixtures.c $(CORE) src/probe.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $(filter %.c,$^) -o $@ $(LDFLAGS)
build/test-p1: tests/test_p1.c | build
	$(CC) $(CPPFLAGS) $(MU_CFLAGS) $(CFLAGS) $(WARN) $< -o $@ $(LDFLAGS) $(MU_LIBS)
test: build/test-image-pdf build/test-image-match build/test-background build/test-compare build/notebridge build/fixtures build/test-p1 build/test-session build/controlled build/test-translation build/test-study build/test-local build/test-visual
	build/test-image-match
	build/test-image-pdf
	build/test-background
	build/test-p1
	build/test-session
	build/test-translation
	build/test-local
	build/test-visual
	build/test-study
	build/test-compare
	@if test -r samples/real/B-annotated.pdf; then \
		build/controlled regression samples/real/B-annotated.pdf > build/controlled-audit.tsv && \
		tail -1 build/controlled-audit.tsv; \
	else \
		printf '%s\n' 'SKIP: private B PDF not provided; real Ink audit not run.'; \
	fi
test-real: build/notebridge build/controlled
	@test -r samples/real/B-annotated.pdf || { printf '%s\n' 'Missing private development fixture: samples/real/B-annotated.pdf'; exit 1; }
	@test -r docs/p1/controlled/C-inserted.pdf || { printf '%s\n' 'Missing private controlled C: docs/p1/controlled/C-inserted.pdf'; exit 1; }
	$(MAKE) test
clean:
	$(RM) build/test-image-match build/test-image-pdf
	$(RM) build/test-background build/test-compare build/notebridge build/fixtures build/test-p1 build/gtk-smoke build/test-session build/controlled build/test-translation build/test-study build/test-local build/test-visual
build/gtk-smoke: tests/gtk_smoke.c | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $< -o $@ $(LDFLAGS) $(GTK)
.PHONY: all test test-real clean
build/controlled: tests/controlled.c | build
	$(CC) $(CPPFLAGS) $(MU_CFLAGS) $(CFLAGS) $(WARN) $< -o $@ $(LDFLAGS) $(MU_LIBS)
build/test-visual: tests/test_visual.c
build/test-image-pdf: tests/test_image_pdf.c
build/test-local: tests/test_local.c
build/test-session: tests/test_session.c
build/test-translation: tests/test_translation.c
build/test-background: tests/test_background.c src/background.c src/background.h
build/test-background: LDFLAGS += -Wl,--wrap=work_progress,--wrap=work_commit,--wrap=work_cancel
build/test-image-pdf build/test-background build/test-session build/test-translation build/test-local build/test-visual: src/work.c src/work.h src/local_match.c src/local_match.h src/compare.c src/compare.h src/pdf_text.c src/pdf_text.h src/mupdf_io.c src/review_log.c src/visual_review.c src/session.h src/mupdf_io.h src/review_log.h src/visual_review.h | build
	$(CC) $(CPPFLAGS) $(MU_CFLAGS) $(CFLAGS) $(WARN) $(filter %.c,$^) -o $@ $(LDFLAGS) $(MU_LIBS) $(shell pkg-config --cflags --libs glib-2.0 lept)
build/test-study: tests/test_study.c src/study.c src/study.h src/pdf_text.c src/pdf_text.h | build
	$(CC) $(CPPFLAGS) $(MU_CFLAGS) $(CFLAGS) $(WARN) $(filter %.c,$^) -o $@ $(LDFLAGS) $(MU_LIBS) $(shell pkg-config --cflags --libs glib-2.0 gdk-pixbuf-2.0)

build/test-compare: src/work.c src/work.h tests/test_compare.c src/compare.c src/compare.h src/pdf_text.c src/pdf_text.h | build
	$(CC) $(CPPFLAGS) $(MU_CFLAGS) $(CFLAGS) $(WARN) $(filter %.c,$^) -o $@ $(LDFLAGS) $(MU_LIBS) $(shell pkg-config --cflags --libs glib-2.0)
