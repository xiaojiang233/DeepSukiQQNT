import { createRoot } from "react-dom/client";
import "../static/tokens.css";
import "../static/base.css";
import "../static/components.css";
import "../static/layout.css";
import "../static/pages.css";
import { App } from "./app/App";

const container = document.getElementById("root");
if (!container) throw new Error("missing #root container");

createRoot(container).render(<App />);
