import { defineConfig } from "vite";
import tailwindcss from "@tailwindcss/vite";
import react from "@vitejs/plugin-react";
import { execFileSync } from "node:child_process";

function git(args: string[]): string {
  try { return execFileSync("git", args, { cwd: new URL(".", import.meta.url), encoding: "utf8", stdio: ["ignore", "pipe", "ignore"] }).trim(); }
  catch { return ""; }
}
const gitCommit = git(["rev-parse", "HEAD"]);
const suppliedCommit = process.env.DEEPSUKI_BUILD_COMMIT ?? "";
const commit = gitCommit || (/^[a-f0-9]{40}$/i.test(suppliedCommit) ? suppliedCommit : "");
const dirty = gitCommit ? Boolean(git(["status", "--porcelain", "--untracked-files=normal"]))
  : process.env.DEEPSUKI_BUILD_DIRTY === "1";

export default defineConfig({
  plugins: [react(), tailwindcss()],
  define: { __BUILD_COMMIT__: JSON.stringify(commit), __BUILD_DIRTY__: JSON.stringify(dirty) },
  base: "/",
  build: { outDir: "dist", emptyOutDir: true },
  server: { proxy: { "/api": "http://127.0.0.1:6099" } },
});
