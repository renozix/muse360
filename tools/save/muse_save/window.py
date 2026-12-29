"""Ventana sobre el mismo código que la línea de órdenes."""
import queue
import threading
import tkinter as tk
from tkinter import filedialog, messagebox, ttk

from muse_convert.errors import ConvertError

from . import import_file, pc_save
from .cli import REPLACES, prepare

TITLE = "Pasar la partida de PC a Xbox 360"


class Window(ttk.Frame):
    def __init__(self, root, saves=None):
        super().__init__(root, padding=16)
        self.root = root
        self.saves = list(pc_save.find_saves() if saves is None else saves)
        self.result = None          # lo último revisado; se olvida si cambia la partida o la carpeta del port
        self.answers = queue.Queue()
        self.port, self.profile, self.out = tk.StringVar(), tk.StringVar(), tk.StringVar()
        self.status = tk.StringVar()

        self.columnconfigure(1, weight=1)
        self.choice = ttk.Combobox(self, state="readonly", width=52)
        self.choice.bind("<<ComboboxSelected>>", self.forget)
        self.row(0, "Partida de PC", self.choice, self.browse_save)
        self.row(1, "Carpeta del port", ttk.Entry(self, textvariable=self.port), self.browse_port)
        ttk.Label(self, text="La que contiene default.xex y la carpeta datos.").grid(row=2, column=1, sticky="w")
        self.row(3, "Perfil (opcional)", ttk.Entry(self, textvariable=self.profile))
        ttk.Label(self, text="Nombre del perfil de la consola. Vacío: vale para cualquiera.").grid(
            row=4, column=1, sticky="w")
        self.row(5, "Guardar en", ttk.Entry(self, textvariable=self.out), self.browse_out)
        ttk.Label(self, textvariable=self.status, justify="left", wraplength=560).grid(
            row=6, column=0, columnspan=3, sticky="w", pady=14)
        buttons = ttk.Frame(self)
        buttons.grid(row=7, column=0, columnspan=3, sticky="e")
        self.review_button = ttk.Button(buttons, text="Revisar", command=self.review)
        self.review_button.grid(row=0, column=0, padx=(0, 8))
        self.save_button = ttk.Button(buttons, text="Guardar importar.sav", command=self.save, state="disabled")
        self.save_button.grid(row=0, column=1)

        self.show_saves(0)
        self.port.trace_add("write", self.forget)
        self.status.set("Elige la carpeta del port y pulsa Revisar. La partida de PC solo se lee." if self.saves else
                        "No se encontró ninguna partida en este equipo: elígela con Examinar.")

    def row(self, index, text, field, browse=None):
        ttk.Label(self, text=text).grid(row=index, column=0, sticky="w", padx=(0, 12), pady=4)
        field.grid(row=index, column=1, sticky="ew", pady=4)
        if browse:
            ttk.Button(self, text="Examinar…", command=browse).grid(row=index, column=2, padx=(8, 0))

    def show_saves(self, index):
        self.choice["values"] = ["%d: %s" % (i, pc_save.describe(path)) for i, path in enumerate(self.saves, 1)]
        if self.saves:
            self.choice.current(index)

    def browse_save(self):
        name = filedialog.askopenfilename(parent=self.root, title="Partida de PC",
                                          filetypes=[("Partida de Muse Dash", "*.sav"), ("Todos", "*.*")])
        if name:
            self.saves.append(name)
            self.show_saves(len(self.saves) - 1)
            self.forget()

    def browse_port(self):
        name = filedialog.askdirectory(parent=self.root, title="Carpeta del port", mustexist=True)
        if name:
            if self.out.get() in ("", self.port.get()):
                self.out.set(name)
            self.port.set(name)

    def browse_out(self):
        name = filedialog.askdirectory(parent=self.root, title="Dónde guardar importar.sav", mustexist=True)
        if name:
            self.out.set(name)

    def forget(self, *_):
        self.result = None
        self.save_button["state"] = "disabled"

    def review(self):
        if not self.saves or not self.port.get().strip():
            self.status.set("Falta la partida de PC." if not self.saves else "Falta la carpeta del port.")
            return
        self.forget()
        self.review_button["state"] = "disabled"
        self.status.set("Leyendo…")
        source = (self.saves[self.choice.current()], self.port.get().strip())
        # Leer los datos del port de una memoria USB tarda: va en otro hilo y la ventana sigue viva.
        threading.Thread(target=self.work, args=(source,), daemon=True).start()
        self.after(50, self.wait, source)

    def work(self, source):
        try:
            self.answers.put(prepare(*source))
        except ConvertError as error:
            self.answers.put(str(error))
        except OSError as error:
            self.answers.put(error.strerror or "Fallo al leer.")
        except Exception as error:      # sin esto, la ventana se quedaría esperando para siempre
            self.answers.put("Fallo interno (%s)." % type(error).__name__)

    def wait(self, source):
        try:
            answer = self.answers.get_nowait()
        except queue.Empty:
            self.after(50, self.wait, source)
            return
        self.review_button["state"] = "normal"
        if isinstance(answer, str):
            self.status.set(answer)
        elif source != (self.saves[self.choice.current()], self.port.get().strip()):
            self.status.set("Has cambiado algo mientras se leía: pulsa Revisar otra vez.")
        else:
            self.result = answer
            self.status.set("\n".join(answer.summary() + ["", REPLACES]))
            self.save_button["state"] = "normal"

    def save(self):
        folder = self.out.get().strip() or self.port.get().strip()
        try:
            profile = import_file.profile_hash(self.profile.get())
            try:
                path = import_file.write(folder, self.result.entries, profile)
            except FileExistsError:
                if not messagebox.askyesno(TITLE, "Ya hay un importar.sav en esa carpeta. ¿Sustituirlo?",
                                           parent=self.root, default="no", icon="warning"):
                    return
                path = import_file.write(folder, self.result.entries, profile, overwrite=True)
        except (ConvertError, OSError) as error:
            messagebox.showerror(TITLE, str(error), parent=self.root)
            return
        self.status.set("Escrito y comprobado: %s\nTiene que estar junto a default.xex cuando arranques el port." % path)


def main():
    try:
        import ctypes
        ctypes.windll.shcore.SetProcessDpiAwareness(1)      # sin esto, Windows amplía la ventana y se ve borrosa
    except (ImportError, AttributeError, OSError):
        pass
    root = tk.Tk()
    root.title(TITLE)
    root.resizable(True, False)
    Window(root).pack(fill="both", expand=True)
    root.mainloop()
    return 0
