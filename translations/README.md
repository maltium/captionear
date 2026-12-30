# Translating Captionear

1. Copy `template.ts` to `captionear_<language>.ts`, such as `captionear_de.ts` or `captionear_pt_BR.ts`.
2. In its first lines, add the language to the `TS` tag: `<TS version="2.1" language="de" sourcelanguage="en">`.
3. Translate it, for example with Qt Linguist. Keep `%1`, `%2` and `%n` in the text; they are replaced by
   names and numbers. The texts under `Problem` follow "Subtitles stopped:", so they start in lower case.
4. Build the app as described in the main README, and try it with `LANGUAGE=de build/src/captionear`.
   On Windows, switch the display language of Windows instead.
5. Add a line such as `Comment[de]=…` to `packaging/captionear.desktop`, for the desktop's app menu.

The app uses the system's language if there is a file for it, and English otherwise. Texts that aren't
translated yet appear in English.

After changing texts in the source code, run `cmake --build build --target update_translations` to bring all
files up to date. `captionear_en.ts` only holds singular and plural forms, such as "1 line" and "2 lines".
