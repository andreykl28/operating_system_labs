# Пересборка отчётов

Все отчёты используют общий шаблон LaTeX. В Ubuntu для сборки нужны пакеты `texlive-latex-extra`, `texlive-lang-cyrillic`, `texlive-lang-greek` и `texlive-fonts-extra`. Они предоставляют `pdflatex`, шрифты Tempora и нужные кодировки.

Из корня репозитория отчёт для ЛР5 можно пересобрать командой `make -C lab5 report`. Для другой работы укажите её каталог вместо `lab5`.
