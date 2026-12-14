# ViceMap — Filtro Interativo de Mapa para GTA VI (ViceHook)

Plugin `.asi` para GTA VI (via ViceHook / VODKA / larp) que adiciona uma barra lateral interativa inspirada no [jeanropke/GTAVIMap](https://jeanropke.github.io/GTAVIMap/) para filtrar marcadores diretamente no mapa do jogo usando `F6`.

## Recursos

- **Banco de dados completo do GTAVIMap** (`ViceMapData.bin`): mais de 17.200 marcadores em PT-BR organizados em 6 seções (`LOCAIS`, `ROUBOS`, `COLEÇÕES`, `ATIVIDADES`, `EASTER EGGS`, `VEÍCULOS`).
- **Interface fiel ao mapa interativo**: barra lateral à esquerda com botões `Mostrar todos` / `Ocultar todos`, barra de pesquisa em tempo real (insensível a acentos), acordeão expansível, subcategorias e lista de pontos por distância.
- **Anti-conflito inteligente com o `ViceRadio.asi`**: com `require_map_open=1` (padrão), `F6` abre o **ViceMap** quando o mapa/pause está aberto, e continua abrindo a rádio quando você está dirigindo com o mapa fechado.
- **Priorização por proximidade**: mantém até `max_blips` (padrão `250`) blips ativos no mapa do jogo, sempre priorizando marcadores fixados e os pontos mais próximos do jogador.
- **Persistência automática**: seleções e configurações ficam salvas em `ViceMap.ini`.

## Controles (com a barra lateral aberta)

- **Mouse**: clicar em seções, checkboxes de grupos/subcategorias, barra de busca, marcadores ou barra de rolagem.
- **Teclado**:
  - `F6` ou `Esc`: fechar barra lateral
  - `↑` / `↓` / `PgUp` / `PgDn`: navegar
  - `Espaço` / `←` / `→`: ligar/desligar grupo ou categoria selecionada
  - `Enter`: expandir seção, abrir subcategorias ou focar marcador no mapa
  - `/` ou `Tab`: ativar caixa de pesquisa
  - `Backspace`: voltar nível (ou apagar letra na busca)
- **Controle Xbox**: `D-Pad` navega, `A` abre/foca, `X` ativa/desativa filtro, `B` volta/fecha, `Analógico Direito` rola a lista.

## Instalação

Copie para a pasta `mods\` do seu runner (ex.: `%LOCALAPPDATA%\larp\mods\`):
- `dist/ViceMap.asi`
- `dist/ViceMapData.bin`
- `dist/ViceMap.ini`

## Compilação e Atualização dos Dados

```powershell
python scripts\fetch_gtavimap_data.py
.\build.bat
```
