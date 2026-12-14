# ViceMap — Filtro Interativo de Mapa para GTA VI (ViceHook)

Plugin `.asi` para GTA VI (via ViceHook / VODKA / larp) que adiciona uma barra lateral interativa inspirada no [jeanropke/GTAVIMap](https://jeanropke.github.io/GTAVIMap/) para filtrar marcadores diretamente no mapa do jogo usando `F6`.

## Recursos

- **Banco de dados completo do GTAVIMap** (`ViceMapData.bin`): mais de 17.200 marcadores em PT-BR organizados em 6 seções (`LOCAIS`, `ROUBOS`, `COLEÇÕES`, `ATIVIDADES`, `EASTER EGGS`, `VEÍCULOS`).
- **Interface fiel ao mapa interativo**: barra lateral à esquerda com botões `Mostrar todos` / `Ocultar todos`, barra de pesquisa em tempo real (insensível a acentos), acordeão expansível, subcategorias e lista de pontos por distância.
- **Anti-conflito inteligente com o `ViceRadio.asi`**: com `require_map_open=1` e `allow_on_foot=1` (padrão), `F6` abre o **ViceMap** no **Mapa/Pause** ou **a pé**, e continua abrindo a rádio quando você está dirigindo com o mapa fechado.
- **Sincronização do Mapa de Pausa**: o GTA VI pausa a thread de scripts enquanto a tela de Mapa está aberta — se você alterar filtros dentro do Mapa, aparecerá o aviso `PENDENTE: Feche o Mapa (R/Esc) e reabra para aplicar!`. Ao apertar **`F6` a pé** (fora de veículos), os filtros aplicam **ao vivo na hora** sem precisar fechar o mapa.
- **Priorização por proximidade**: mantém até `max_blips` (padrão `120`) blips ativos no mapa do jogo, sempre priorizando marcadores fixados e os pontos mais próximos do jogador.
- **Zero conflito com mouse e mapa do jogo**: a barra lateral ignora cliques do mouse por padrão (`mouse_control=0`) e usa teclas dedicadas (Numpad / `I-J-K-L-O-U`) para não interferir na navegação do mapa nem do cursor.
- **Persistência automática**: seleções e configurações ficam salvas em `ViceMap.ini`.

## Controles (com a barra lateral aberta)

O menu foi configurado com teclas dedicadas que não conflitam com as setas, `Enter`, `Espaço`, `Esc` ou cursor do mapa do GTA VI:

- **`Num 8` / `I`** e **`Num 2` / `K`**: subir / descer na lista (`Num 9`/`Num 3` ou `PgUp`/`PgDn`: rolar rápido)
- **`Num 5` / `O`**: ativar ou desativar o grupo/categoria selecionada (ou expandir/recolher seção)
- **`Num 6` / `L`**: abrir subcategorias ou focar/fixar um marcador no mapa
- **`Num 4` / `J`** ou **`Backspace`**: voltar ao nível anterior
- **`Num +` / `Home`**: **Mostrar todos** (ou mostrar o grupo aberto)
- **`Num -` / `End`**: **Ocultar todos** (ou ocultar o grupo aberto)
- **`Num 0` / `U` / `/` / `Tab`**: ativar ou sair da **Pesquisar marcadores** (dentro da busca, `Enter` seleciona e `Backspace` apaga)
- **`F6`**: abrir / fechar a barra lateral

> Dica: caso prefira clicar na barra lateral com o mouse em vez de usar o teclado, mude `mouse_control=1` em `ViceMap.ini`.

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
