import { createRoot } from "react-dom/client";
import "../static/tokens.css";
import "../static/base.css";
import "../static/components.css";
import "../static/layout.css";
import "../static/pages.css";
import "./glass-utilities.css";
import "./components/liquid-glass/glass-layer.css";
import "./components/liquid-glass/glass-popup.css";
import "./components/liquid-glass/glass-search.css";
import "../static/liquid-theme.css";
import "../static/workspace.css";
import { App } from "./app/App";

const container = document.getElementById("root");
if (!container) throw new Error("missing #root container");

createRoot(container).render(<App />);
