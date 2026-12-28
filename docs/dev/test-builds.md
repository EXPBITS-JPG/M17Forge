# Test builds for one person

Sometimes a change needs trying by the person who reported the problem, before it is in any release. The site has a page for that, `/trial/`, which opens a test build with a code. It is in no menu; the installer has one small link to it under its steps.

GitHub Pages can't check a code and everything it serves is public, so the build is published **encrypted** and the code is the key. The file's name and its AES-256-GCM key are both derived from the code in the browser (PBKDF2), and the code itself is sent nowhere. What is public is that a test exists, its size and the day it ends; its name, radio, text and image are not.

- One code per person, so one can be revoked without the others.
- A code works for 7 days (`--days`). The page refuses it afterwards and `.github/workflows/trials-prune.yml` deletes the file every day. Someone who already installed or downloaded the build keeps it.
- With a test open, the installer offers only that build, says on every step that it is a test version, and has a link to leave it. Closing the tab leaves it too. If the code stops working the installer says so and doesn't install the release in its place.
- **Never publish an image with tables that must not be passed on** (the ETSI codec tables): the encryption doesn't change what was handed to that person.

The files are on the `pruebas` branch, apart from `gh-pages`: a release replaces all of that branch, and a test needs no release.

## Making one

Package the image as a release would (`--version` is what the installer shows), then add it to a checkout of `pruebas`:

```sh
make BOARD=md9600 UI_LANG=es -j8
python3 tools/release.py --board md9600 --lang es --version test-sfr-1 --out build/trial
node tools/trial.mjs add ../pruebas --firmware build/trial --title "SFR user on the MD-9600" --en what.en.txt --es what.es.txt
```

It prints the code, which is kept nowhere: write down who has it. The text files say what to try, a paragraph a line. Several images in the directory are one test (a radio each, or a language each).

Publish by replacing the branch's only commit, so a deleted test isn't left in the history:

```sh
cd ../pruebas && git add -A && git commit --amend --reset-author -m "Test builds" && git push --force-with-lease origin pruebas
```

Send the person `https://pyopower.github.io/M17Forge/trial/` and the code, or both in one link: `.../trial/#XXXX-XXXX-XXXX-XXXX` (a browser doesn't send what follows the `#`).

`node tools/trial.mjs revoke ../pruebas CODE` takes one back; publish the same way. GitHub may serve the old file for some 5 minutes.

To try the page on this computer, put the files in `build/site/trials/` and serve `build/site`: on `localhost` the page reads them from there.
