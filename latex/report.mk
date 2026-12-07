PDFLATEX ?= pdflatex
PDFLATEXFLAGS ?= -interaction=nonstopmode -halt-on-error -file-line-error -no-shell-escape

.PHONY: all clean
all:
	@set -eu; \
	work=$$(mktemp -d .report.XXXXXX); \
	trap 'rm -rf "$$work"' EXIT; \
	$(PDFLATEX) $(PDFLATEXFLAGS) -output-directory="$$work" report.tex; \
	$(PDFLATEX) $(PDFLATEXFLAGS) -output-directory="$$work" report.tex; \
	mv "$$work/report.pdf" report.pdf

clean:
	rm -f report.aux report.log report.out report.toc
