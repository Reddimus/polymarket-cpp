# VHS terminal demo for polymarket-cpp (read-only public market exploration)
Output docs/assets/demo.gif

Set Shell "bash"
Set FontSize 14
Set Width 960
Set Height 460
Set Padding 18
Set Theme "Catppuccin Mocha"
Set TypingSpeed 40ms

Hide
Type 'export PS1="$ "'
Enter
Type 'export PATH="$PWD/build/apps:$PATH"'
Enter
Type 'clear'
Enter
Sleep 400ms
Show

Type "polymarket-us-cli --version"
Enter
Sleep 800ms

Type "polymarket-us-cli --public-health --pretty"
Enter
Sleep 1500ms

Type "polymarket-us-cli --public-markets 4 --pretty"
Enter
Sleep 2500ms

Type "polymarket-us-cli --help | head -n 11"
Enter
Sleep 2200ms
