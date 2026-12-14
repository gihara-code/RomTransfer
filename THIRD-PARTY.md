# Componentes de terceiros

## DejaVu Sans Mono (fonte)
- `tools/DejaVuSansMono.ttf` é distribuída sem alterações, e `src/font8x16.h` é a rasterização 8x16 (Latin-1) gerada dela por `tools/genfont.py`.
- Copyright (c) Bitstream, Inc. ("Bitstream Vera"); as alterações do projeto DejaVu são de domínio público.
- Licença: a "Bitstream Vera Fonts Copyright / DejaVu Fonts License", que permite uso, cópia, modificação e distribuição, inclusive comercial, sob as condições do texto da licença. O texto completo está embutido no próprio arquivo `.ttf` (tabela `name`) e em <https://dejavu-fonts.github.io/License.html>.
- Condição principal: o aviso de copyright e a licença acompanham a fonte; versões modificadas da fonte não podem usar os nomes "Bitstream" nem "Vera".

## SDL2 (biblioteca, ligada em tempo de execução)
- Licença zlib. <https://www.libsdl.org/license.php>
- Não é distribuída neste repositório; o ROCKNIX já a fornece no aparelho.

## Observações
- O app não inclui nem copia código do PortMaster ou do ROCKNIX; apenas lê a estrutura de arquivos dos ports instalados.
